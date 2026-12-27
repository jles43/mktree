#include <ctype.h>
#include <dos.h>
#include <errno.h>
#include <limits.h>
#include <string.h>

#include "internal.h"

#define HIDDEN_PREFIX "hidden "

/* Read one record. Return 1, 0 at EOF, or -1 on invalid input. */
static int read_record(FILE *input, char *line, size_t capacity)
{
    size_t length = 0;
    int ch;

    while ((ch = fgetc(input)) != EOF && ch != '\n') {
        if (ch == 0x1a) {
            ch = fgetc(input);
            if (ch != EOF)
                return -1;
            break;
        }
        if (ch == '\0' || length == capacity - 1)
            return -1;
        line[length++] = (char)ch;
    }
    if (ch == EOF && (ferror(input) || length == 0))
        return ferror(input) ? -1 : 0;
    if (length > 0 && line[length - 1] == '\r')
        --length;
    line[length] = '\0';
    return 1;
}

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
            *p = '\\';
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

/* Read an unsigned decimal and advance the cursor. Return 1 on success. */
static int read_decimal(char **text, unsigned long *value)
{
    char *end;

    if (!isdigit((unsigned char)**text))
        return 0;
    errno = 0;
    *value = strtoul(*text, &end, 10);
    *text = end;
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

    if (value > 21071231UL || year < 1980 || year > 2107 ||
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
    if (strchr(name, '/') != NULL || !normalize_path(name) ||
        strlen(name) > NAME_MAX)
        return "invalid file name";
    if (strlen(name) + 1 >= capacity - dir_length)
        return "destination path is too long";

    path[dir_length] = '\\';
    strcpy(path + dir_length + 1, name);
    *content = skip_spaces(end);
    return NULL;
}

/* Test whole components so TEST is not mistaken for a parent of TESTS. */
static int inside_destination(const MkTree *tree, const char *path)
{
    size_t n = strlen(tree->destination);

    return strnicmp(tree->destination, path, n) == 0 &&
        (path[n] == 0 || path[n] == '\\' || tree->destination[n - 1] == '\\');
}

/* Resolve a source relative to the template without opening it. */
static const char *resolve_source(const MkTree *tree, char *source,
    size_t length, char *result)
{
    char path[_MAX_PATH];
    const char *base = tree->template_path;
    size_t prefix = 0;
    size_t i;

    if (source[0] != '\\' && source[0] != '/' &&
        (length < 2 || source[1] != ':'))
        prefix = strrchr(base, '\\') + 1 - base;
    if (length >= sizeof(path) - prefix)
        return "copy source path is too long";
    memcpy(path, base, prefix);
    for (i = 0; i < length; ++i)
        path[prefix + i] = source[i] == '/' ? '\\' : source[i];
    path[prefix + length] = 0;
    if (!_fullpath(result, path, _MAX_PATH))
        return "invalid copy source path";
    if (inside_destination(tree, result))
        return "copy source inside destination";
    return NULL;
}

/* Decode the payload in scratch space and leave file I/O to the writer. */
static const char *parse_content(MkTree *tree, struct entry *item,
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
        error = resolve_source(tree, source, length, source_path);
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

/* Retain a record and its variable-length data in one allocation. */
static int append_entry(MkTree *tree, const struct entry *item)
{
    size_t size = strlen(item->path) + 1;
    size_t bytes = item->data ? (size_t)item->count : 0;
    struct entry *entry = malloc(sizeof(*entry) + size + bytes);

    if (!entry) {
        record_error(tree, item->line, "out of memory");
        return MKTREE_ERR_NOMEM;
    }
    *entry = *item;
    entry->path = (char *)(entry + 1);
    memcpy(entry->path, item->path, size);
    if (bytes) {
        entry->data = entry->path + size;
        memcpy(entry->data, item->data, bytes);
    }
    entry->prev = tree->tail;
    if (tree->tail)
        tree->tail->next = entry;
    else
        tree->head = entry;
    tree->tail = entry;
    return MKTREE_OK;
}

/* Match DOS and OS/2 paths without regard to case. */
static int known_path(const MkTree *tree, const char *path)
{
    const struct entry *entry;

    for (entry = tree->tail; entry; entry = entry->prev) {
        if (stricmp(entry->path, path) == 0)
            return entry->kind == DIRECTORY_ENTRY ? 1 : -1;
    }
    return 0;
}

/* Directory paths always start at the root, never at the previous D. */
static const char *parse_directory(MkTree *tree, struct entry *item,
    char *path)
{
    char *parent;
    size_t root = strlen(tree->destination);

    item->kind = DIRECTORY_ENTRY;
    if (!strncmp(path, HIDDEN_PREFIX, sizeof(HIDDEN_PREFIX) - 1)) {
        item->props.attributes = _A_HIDDEN;
        path += sizeof(HIDDEN_PREFIX) - 1;
    }
    if (!normalize_path(path))
        return "invalid relative directory path";
    if (root + 1 + strlen(path) >= _MAX_PATH)
        return "destination path is too long";
    strcpy(item->path, tree->destination);
    item->path[root] = '\\';
    strcpy(item->path + root + 1, path);
    parent = strrchr(item->path + root + 1, '\\');
    if (parent) {
        *parent = 0;
        if (known_path(tree, item->path) != 1)
            return "parent directory must be declared first";
        *parent = '\\';
    }
    return NULL;
}

/* Parse one nonempty record and update the current directory on D. */
static int parse_record(MkTree *tree, char *line, unsigned long number,
    const char **directory)
{
    struct entry item = { 0 };
    char path[_MAX_PATH];
    char source[_MAX_PATH];
    char *content;
    const char *error;
    int rc;

    item.line = number;
    item.path = path;
    if (!strncmp(line, "D ", 2)) {
        error = parse_directory(tree, &item, line + 2);
    } else if (!strncmp(line, "F ", 2)) {
        if (!*directory)
            return record_error(tree, number, "F requires a preceding D");
        strcpy(path, *directory);
        error = file_destination(line + 2, path, sizeof(path), &content);
        if (!error)
            error = parse_content(tree, &item, content, source);
    } else {
        error = "expected D [hidden] path or F name content";
    }
    if (error)
        return record_error(tree, number, error);
    if (known_path(tree, path))
        return record_error(tree, number, "duplicate destination path");
    rc = append_entry(tree, &item);
    if (!rc && item.kind == DIRECTORY_ENTRY)
        *directory = tree->tail->path;
    return rc;
}

/* Release complete or partially parsed records owned by this handle. */
void free_entries(MkTree *tree)
{
    struct entry *entry;

    while (tree->head) {
        entry = tree->head;
        tree->head = entry->next;
        free(entry);
    }
    tree->tail = NULL;
}

/* Validate all records before allowing any change to the destination. */
int parse_template(MkTree *tree, FILE *input)
{
    char line[4096];
    const char *directory = NULL;
    unsigned long number = 0;
    int result;

    if (!tree->destination[0] || !strrchr(tree->template_path, '\\'))
        return MKTREE_ERR_INVALID_PATH;
    if (inside_destination(tree, tree->template_path))
        return record_error(tree, 0, "template inside destination");
    while ((result = read_record(input, line, sizeof(line))) != 0) {
        ++number;
        if (result < 0)
            return record_error(tree, number, ferror(input) ?
                "template read failed" : "invalid or overlong line");
        if (*line) {
            result = parse_record(tree, line, number, &directory);
            if (result)
                return result;
        }
    }
    return MKTREE_OK;
}
