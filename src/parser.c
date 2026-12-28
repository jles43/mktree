#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <string.h>

#include "internal.h"

#define HIDDEN_PREFIX "hidden "

#define BUFFER_SIZE 4096

static char input_buffer[BUFFER_SIZE];
static char line_buffer[BUFFER_SIZE];

struct parser {
    MkTree *tree;
    const char *base_dir;
    size_t base_length;
    struct entry *directory;
    unsigned long number;
    size_t length;
    char pending_eol;
    int dos_eof;
    int empty_tree;
};

/* Validate a relative path and convert separators in place. */
static int normalize_path(char *path)
{
    char *component = path;
    char *p;

    if (strlen(path) >= _MAX_PATH)
        return 0;
    for (p = path; ; ++p) {
        if (*p == '/' || *p == '\0') {
            if (p == component || *component == ' ' ||
                p[-1] == '.' || p[-1] == ' ')
                return 0;
            if (*p == '\0')
                return 1;
            *p = PATH_SEP;
            component = p + 1;
        } else if ((unsigned char)*p < ' ' ||
                   strchr("\\:\"<>|?*", *p) != NULL) {
            return 0;
        }
    }
}

/* Return the first character after spaces and tabs. */
static char *skip_spaces(char *text)
{
    while (*text == ' ' || *text == '\t')
        ++text;
    return text;
}

/* Parse a decimal in the same 32-bit range on all hosts. Advance the
 * cursor over the digits and return zero on overflow or missing input.
 */
static int read_decimal(char **text, unsigned long *value)
{
    char *end;

    if (!isdigit((unsigned char)**text))
        return 0;
    errno = 0;
    *value = strtoul(*text, &end, 10);
    *text = end;
#if ULONG_MAX > UINT32_MAX
    if (*value > UINT32_MAX)
        return 0;
#endif
    return errno != ERANGE;
}

/* Decode quoted text in place and return the suffix or NULL on error. */
static char *decode_text(char *text)
{
    char *read = text + 1;
    char *write = text;

    while (*read != '"') {
        int ch = (unsigned char)*read++;

        if (ch == '\0')
            return NULL;
        if (ch == '\\') {
            ch = (unsigned char)*read++;
            if (ch == 'n')
                ch = '\n';
            else if (ch != '\\' && ch != '"')
                return NULL;
        }
        *write++ = (char)ch;
    }
    *write = '\0';
    return read + 1;
}

/* Pack calendar fields into a DOS date. */
static unsigned pack_date(unsigned year, unsigned month, unsigned day)
{
    return ((year - 1980U) << 9) | (month << 5) | day;
}

/* Convert YYYYMMDD to a DOS date, returning zero for invalid dates. */
static unsigned parse_date(unsigned long value)
{
    static const unsigned char days_in_month[] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    unsigned year = (unsigned)(value / 10000UL);
    unsigned month = (unsigned)(value / 100UL % 100UL);
    unsigned day = (unsigned)(value % 100UL);
    unsigned days;

    if (value < 19800101UL || value > 21071231UL ||
        month < 1 || month > 12)
        return 0;
    days = days_in_month[month - 1];
    if (month == 2 && year % 4 == 0 &&
        (year % 100 != 0 || year % 400 == 0))
        ++days;
    if (day < 1 || day > days)
        return 0;
    return pack_date(year, month, day);
}

/* Parse file properties into props. Return NULL or an error message. */
static const char *read_properties(char *text, struct file_properties *props)
{
    while (*text != '\0') {
        char *token;
        size_t length;
        unsigned attr;

        if (*text != ' ' && *text != '\t')
            return "expected space before file property";
        token = text = skip_spaces(text);
        length = strcspn(token, " \t");
        if (length == 0)
            break;
        text += length;

        if (length == 6 && strncmp(token, "hidden", 6) == 0)
            attr = _A_HIDDEN;
        else if (length == 6 && strncmp(token, "system", 6) == 0)
            attr = _A_SYSTEM;
        else if (length == 4 && strncmp(token, "date", 4) == 0) {
            unsigned long value;

            token = text = skip_spaces(text);
            if (props->date != 0 || !read_decimal(&text, &value) ||
                text - token != 8 || (props->date = parse_date(value)) == 0)
                return "expected one valid date yyyyMMdd";
            continue;
        } else if (length == 4 && strncmp(token, "time", 4) == 0) {
            unsigned long value;
            unsigned hour, minute, second;

            token = text = skip_spaces(text);
            if (props->has_time || !read_decimal(&text, &value) ||
                text - token != 6)
                return "expected one valid time hhmmss";
            hour = (unsigned)(value / 10000UL);
            minute = (unsigned)(value / 100UL % 100UL);
            second = (unsigned)(value % 100UL);
            if (hour > 23 || minute > 59 || second > 59)
                return "expected one valid time hhmmss";
            props->time = (hour << 11) | (minute << 5) | (second / 2);
            props->has_time = 1;
            continue;
        } else {
            return "unknown file property";
        }

        if (props->attributes & attr)
            return "duplicate file attribute";
        props->attributes |= attr;
    }

    if (props->date != 0 && !props->has_time)
        return "date requires time";
    return NULL;
}

/* Return a hexadecimal digit value or 16 for an invalid character. */
static unsigned hex_digit(int ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    ch = toupper((unsigned char)ch);
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return 16;
}

/* Decode bytes in place. Return the suffix or NULL on invalid input. */
static char *decode_hex(char *text, size_t *length)
{
    char *start = text;
    char *read = text;

    *length = 0;
    while (strcspn(read, " \t") == 2) {
        unsigned high = hex_digit((unsigned char)read[0]);
        unsigned low = hex_digit((unsigned char)read[1]);

        if (high == 16 || low == 16)
            return NULL;
        start[(*length)++] = (char)(high * 16 + low);
        read += 2;
        text = read;
        read = skip_spaces(read);
    }
    return *length != 0 ? text : NULL;
}

/* Locate the copy source and return the suffix or NULL on error. */
static char *read_copy_path(char *text, char **source, size_t *length)
{
    char *end;

    text = skip_spaces(text);
    if (*text == '"') {
        *source = ++text;
        end = strchr(text, '"');
        if (end == NULL || end == text)
            return NULL;
        *length = end - text;
        return end + 1;
    }

    *source = text;
    end = text + strcspn(text, " \t");
    if (end == text)
        return NULL;
    *length = end - text;
    return end;
}

/* Append the file name and locate its contents. Return NULL on success. */
static const char *file_destination(char *record, char *path, size_t capacity,
    char **content)
{
    char *name = skip_spaces(record);
    char *end = name + strcspn(name, " \t");
    size_t dir_length = strlen(path);

    if (*end == '\0' || *skip_spaces(end) == '\0')
        return "expected F name content";
    *end++ = '\0';
    if (strchr(name, '/') != NULL || !normalize_path(name))
        return "invalid file name";
#ifndef MKTREE_LINUX
    if (strlen(name) > NAME_MAX)
        return "invalid file name";
#endif
    if (strlen(name) + 1 >= capacity - dir_length)
        return "destination path is too long";

    path[dir_length] = PATH_SEP;
    strcpy(path + dir_length + 1, name);
    *content = skip_spaces(end);
    return NULL;
}

/* Test whole components so TEST is not mistaken for a parent of TESTS. */
static int inside_destination(const MkTree *tree, const char *path)
{
    size_t n = strlen(tree->destination);

    return PATH_NCMP(tree->destination, path, n) == 0 &&
        (path[n] == 0 || path[n] == PATH_SEP ||
         tree->destination[n - 1] == PATH_SEP);
}

/* Only relative copy sources inherit the template directory. Linux
 * treats a backslash or drive-like prefix as part of the file name.
 */
static int relative_source(const char *source, size_t length)
{
#ifdef MKTREE_LINUX
    (void)length;
    return source[0] != '/';
#else
    return source[0] != '\\' && source[0] != '/' &&
        (length < 2 || source[1] != ':');
#endif
}

/* Resolve a source relative to the template without opening it. */
static const char *resolve_source(const struct parser *parser, char *source,
    size_t length, char *result)
{
    char path[_MAX_PATH];
    size_t prefix = 0;

    if (relative_source(source, length))
        prefix = parser->base_length;
    if (prefix >= sizeof(path))
        return "copy source path is too long";
    memcpy(path, parser->base_dir, prefix);
    if (prefix && path[prefix - 1] != PATH_SEP)
        path[prefix++] = PATH_SEP;
    if (length >= sizeof(path) - prefix)
        return "copy source path is too long";
    memcpy(path + prefix, source, length);
    path[prefix + length] = 0;
    if (!resolve_path(result, path))
        return "invalid copy source path";
    if (inside_destination(parser->tree, result))
        return "copy source inside destination";
    return NULL;
}

/* Decode the payload in scratch space and leave file I/O to the writer. */
static const char *parse_content(struct parser *parser, struct entry *item,
    char *content, char *source_path)
{
    char *rest;
    char *source;
    size_t length;
    const char *error;

    if (*content == '"') {
        item->kind = TEXT_FILE;
        rest = decode_text(content);
        if (!rest)
            return "invalid quoted text";
        item->data = content;
        item->count = strlen(content) + 1;
    } else if (strncmp(content, "hex", 3) == 0 &&
        (content[3] == ' ' || content[3] == '\t')) {
        item->kind = HEX_FILE;
        item->data = skip_spaces(content + 3);
        rest = decode_hex(item->data, &length);
        if (!rest)
            return "expected two hexadecimal digits per byte";
        item->count = length;
    } else if (strncmp(content, "copy", 4) == 0 &&
        (content[4] == ' ' || content[4] == '\t')) {
        item->kind = COPY_FILE;
        rest = read_copy_path(content + 4, &source, &length);
        if (!rest)
            return "expected copy source path";
        error = resolve_source(parser, source, length, source_path);
        if (error)
            return error;
        item->data = source_path;
        item->count = strlen(source_path) + 1;
    } else {
        item->kind = RANDOM_FILE;
        if (strncmp(content, "random", 6) != 0 ||
            (content[6] != ' ' && content[6] != '\t'))
            return "expected quoted text, hex bytes, "
                "random count@seed or copy path";
        rest = skip_spaces(content + 6);
        if (!read_decimal(&rest, &item->count) || *rest++ != '@' ||
            !read_decimal(&rest, &item->seed))
            return "invalid random count@seed";
    }
    return read_properties(rest, &item->props);
}

/* Find an immediate child by absolute path, or the link where a new
 * sibling belongs. The returned link is owned by the tree.
 */
static struct entry **child_slot(struct entry *parent, const char *path)
{
    struct entry **slot = &parent->child;

    while (*slot && PATH_CMP((*slot)->path, path))
        slot = &(*slot)->next;
    return slot;
}

/* Append one unique child with its payload in a single allocation.
 * A new directory becomes the target of subsequent file records.
 */
static int append_entry(struct parser *parser, struct entry *parent,
    const struct entry *item)
{
    struct entry **slot = child_slot(parent, item->path);
    size_t size = strlen(item->path) + 1;
    size_t bytes = item->data ? (size_t)item->count : 0;
    struct entry *entry;

    if (*slot)
        return record_error(parser->tree, item->line,
            "duplicate destination path");
    entry = malloc(sizeof(*entry) + size + bytes);
    if (!entry)
        return memory_error(parser->tree);
    *entry = *item;
    entry->path = (char *)(entry + 1);
    memcpy(entry->path, item->path, size);
    if (bytes) {
        entry->data = entry->path + size;
        memcpy(entry->data, item->data, bytes);
    }
    *slot = entry;
    if (entry->kind == DIRECTORY_ENTRY)
        parser->directory = entry;
    return MKTREE_OK;
}

/* Directory paths always start at the root, never at the previous D. */
static const char *parse_directory(MkTree *tree, struct entry *item,
    char *path, struct entry **parent)
{
    char *slash;
    size_t root = strlen(tree->root.path);

    item->kind = DIRECTORY_ENTRY;
    if (!strncmp(path, HIDDEN_PREFIX, sizeof(HIDDEN_PREFIX) - 1)) {
        item->props.attributes = _A_HIDDEN;
        path += sizeof(HIDDEN_PREFIX) - 1;
    }
    if (!normalize_path(path))
        return "invalid relative directory path";
    if (!root)
        return "missing destination path";
    if (tree->root.path[root - 1] == PATH_SEP)
        --root;
    if (root + 1 + strlen(path) >= _MAX_PATH)
        return "destination path is too long";
    strcpy(item->path, tree->root.path);
    item->path[root] = PATH_SEP;
    strcpy(item->path + root + 1, path);
    *parent = &tree->root;
    path = item->path + root + 1;
    while ((slash = strchr(path, PATH_SEP)) != NULL) {
        *slash = 0;
        *parent = *child_slot(*parent, item->path);
        *slash = PATH_SEP;
        if (!*parent || (*parent)->kind != DIRECTORY_ENTRY)
            return "parent directory must be declared first";
        path = slash + 1;
    }
    return NULL;
}

/* Parse one nonempty record and update the current directory on D. */
static int parse_record(struct parser *parser, char *line)
{
    MkTree *tree = parser->tree;
    unsigned long number = parser->number;
    struct entry item = { 0 };
    char path[_MAX_PATH];
    char source[_MAX_PATH];
    char *content;
    const char *error;
    struct entry *parent = parser->directory;

    if (parser->empty_tree)
        return record_error(tree, number, "D . must stand alone");
    if (!strcmp(line, "D .")) {
        if (tree->root.child)
            return record_error(tree, number, "D . must stand alone");
        parser->empty_tree = 1;
        return MKTREE_OK;
    }
    item.line = number;
    item.path = path;
    if (!strncmp(line, "D ", 2)) {
        error = parse_directory(tree, &item, line + 2, &parent);
    } else if (!strncmp(line, "F ", 2)) {
        if (!parent)
            return record_error(tree, number, "F requires a preceding D");
        strcpy(path, parent->path);
        error = file_destination(line + 2, path, sizeof(path), &content);
        if (!error)
            error = parse_content(parser, &item, content, source);
    } else {
        error = "expected D [hidden] path or F name content";
    }
    if (error)
        return record_error(tree, number, error);
    return append_entry(parser, parent, &item);
}

/* Release descendants before their parent, keeping the parent itself. */
static void free_children(struct entry *parent)
{
    struct entry *entry;

    while (parent->child) {
        entry = parent->child;
        parent->child = entry->next;
        if (entry->child)
            free_children(entry);
        free(entry);
    }
}

/* Drop complete or partial records without freeing the embedded root. */
void free_entries(MkTree *tree)
{
    free_children(&tree->root);
}

/* Count blank lines too. Parsed entries own all retained record data. */
static int finish_record(struct parser *parser)
{
    ++parser->number;
    if (!parser->length)
        return MKTREE_OK;
    line_buffer[parser->length] = 0;
    parser->length = 0;
    return parse_record(parser, line_buffer);
}

/* Pair unlike adjacent terminators once, even across block boundaries. */
static int end_line(struct parser *parser, char ch)
{
    if (parser->pending_eol && parser->pending_eol != ch) {
        parser->pending_eol = 0;
        return MKTREE_OK;
    }
    parser->pending_eol = ch;
    return finish_record(parser);
}

/* Consume a borrowed block. NULL is valid at length zero. Keep a partial
 * line until the last block and stop at the first malformed record.
 */
static int parser_feed(struct parser *parser, const char *data,
    size_t length, int last)
{
    size_t i;
    int rc;
    char ch;

    for (i = 0; i < length; ++i) {
        ch = data[i];
        if (parser->dos_eof || !ch)
            return record_error(parser->tree, parser->number + 1,
                "unexpected data after DOS EOF or embedded NUL");
        if (ch == '\x1a') {
            parser->dos_eof = 1;
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            rc = end_line(parser, ch);
            if (rc)
                return rc;
            continue;
        }
        parser->pending_eol = 0;
        if (parser->length == sizeof(line_buffer) - 1)
            return record_error(parser->tree, parser->number + 1,
                "record too long");
        line_buffer[parser->length++] = ch;
    }
    if (!last)
        return MKTREE_OK;
    if (parser->length)
        return finish_record(parser);
    if (!parser->empty_tree && !parser->tree->root.child)
        return record_error(parser->tree, 1, "empty template");
    return MKTREE_OK;
}

/* Borrow the normalized absolute base for relative copy sources. */
int parse_string(MkTree *tree, const char *data, const char *base_dir)
{
    struct parser parser = { 0 };

    parser.tree = tree;
    parser.base_dir = base_dir;
    parser.base_length = strlen(base_dir);
    return parser_feed(&parser, data, strlen(data), 1);
}

/* Read binary blocks from a borrowed stream, including a final empty
 * block for exact multiples. Never commit a partial line on I/O error.
 */
int parse_template(MkTree *tree, FILE *input)
{
    struct parser parser = { 0 };
    const char *slash = strrchr(tree->template_path, PATH_SEP);
    size_t count;
    int rc;
    int last;

    if (!tree->destination[0] || !slash)
        return MKTREE_ERR_INVALID_PATH;
    if (inside_destination(tree, tree->template_path))
        return record_error(tree, 0, "template inside destination");
    parser.tree = tree;
    parser.base_dir = tree->template_path;
    parser.base_length = slash + 1 - tree->template_path;
    do {
        count = fread(input_buffer, 1, sizeof(input_buffer), input);
        if (ferror(input))
            return source_error(tree, tree->template_path, errno);
        last = feof(input);
        rc = parser_feed(&parser, input_buffer, count, last);
    } while (!rc && !last);
    return rc;
}
