#include <ctype.h>
#include <direct.h>
#include <dos.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define HIDDEN_PREFIX "hidden "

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

static char *skip_spaces(char *text)
{
    while (*text == ' ' || *text == '\t')
        ++text;
    return text;
}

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

struct file_properties {
    unsigned attributes;
    unsigned date;
    unsigned time;
    int has_time;
};

static unsigned pack_date(unsigned year, unsigned month, unsigned day)
{
    return ((year - 1980U) << 9) | (month << 5) | day;
}

static unsigned parse_date(unsigned long value)
{
    static const unsigned char days_in_month[] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    unsigned year = (unsigned)(value / 10000UL);
    unsigned month = (unsigned)(value / 100UL % 100UL);
    unsigned day = (unsigned)(value % 100UL);
    unsigned days;

    if (year < 1980 || year > 2107 || month < 1 || month > 12)
        return 0;
    days = days_in_month[month - 1];
    if (month == 2 && year % 4 == 0 &&
        (year % 100 != 0 || year % 400 == 0))
        ++days;
    if (day < 1 || day > days)
        return 0;
    return pack_date(year, month, day);
}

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
    if (props->has_time && props->date == 0) {
        struct dosdate_t today;

        _dos_getdate(&today);
        if (today.year < 1980 || today.year > 2107)
            return "current date is outside the DOS timestamp range";
        props->date = pack_date(today.year, today.month, today.day);
    }
    return NULL;
}

static int write_random(FILE *file, unsigned long count, unsigned long seed)
{
    while (count != 0) {
        /* Use the high byte of a fixed 32-bit LCG state. */
        seed = (1664525UL * seed + 1013904223UL) & 0xFFFFFFFFUL;
        if (fputc((int)(seed >> 24), file) == EOF)
            return 0;
        --count;
    }
    return 1;
}

static unsigned hex_digit(int ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    ch = toupper((unsigned char)ch);
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return 16;
}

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

static int set_modified_time(const char *path, const struct file_properties *props)
{
    int descriptor = open(path, O_RDWR | O_BINARY);
    unsigned error;

    if (descriptor < 0)
        return 0;
    error = _dos_setftime(descriptor, props->date, props->time);
    return close(descriptor) == 0 && error == 0;
}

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

static int copy_bytes(FILE *source, FILE *destination)
{
    unsigned char buffer[1024];
    size_t count;

    while ((count = fread(buffer, 1, sizeof(buffer), source)) != 0) {
        if (fwrite(buffer, 1, count, destination) != count)
            return 0;
    }
    return !ferror(source);
}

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

static const char *create_file(char *record, char *path, size_t capacity,
                               const char *template_path)
{
    char *content;
    char *rest;
    char *source_name = NULL;
    size_t source_length = 0;
    size_t dir_length = strlen(path);
    unsigned long count = 0;
    unsigned long seed = 0;
    struct file_properties props = { 0, 0, 0, 0 };
    const char *error;
    size_t hex_length = 0;
    int binary;
    int random = 0;
    int descriptor;
    FILE *file;
    FILE *source = NULL;
    int ok;

    error = file_destination(record, path, capacity, &content);
    if (error != NULL)
        return error;
    binary = *content != '"';
    if (!binary) {
        rest = decode_text(content);
        if (rest == NULL)
            return "invalid quoted text";
    } else if (strncmp(content, "hex", 3) == 0 &&
               (content[3] == ' ' || content[3] == '\t')) {
        content = skip_spaces(content + 3);
        rest = decode_hex(content, &hex_length);
        if (rest == NULL)
            return "expected two hexadecimal digits per byte";
    } else if (strncmp(content, "copy", 4) == 0 &&
               (content[4] == ' ' || content[4] == '\t')) {
        rest = read_copy_path(content + 4, &source_name, &source_length);
        if (rest == NULL)
            return "expected copy source path";
    } else {
        random = 1;
        if (strncmp(content, "random", 6) != 0 ||
            (content[6] != ' ' && content[6] != '\t'))
            return "expected quoted text, hex bytes, random count@seed or copy path";
        rest = skip_spaces(content + 6);
        if (!read_decimal(&rest, &count) || *rest++ != '@' ||
            !read_decimal(&rest, &seed))
            return "invalid random count@seed";
    }
    error = read_properties(rest, &props);
    if (error != NULL)
        return error;

    if (source_name != NULL) {
        char source_path[_MAX_PATH];
        size_t prefix = 0;
        size_t i;

        if (source_name[0] != '\\' && source_name[0] != '/' &&
            (source_length < 2 || source_name[1] != ':'))
            prefix = strrchr(template_path, '\\') + 1 - template_path;
        if (source_length >= sizeof(source_path) - prefix)
            return "copy source path is too long";
        memcpy(source_path, template_path, prefix);
        for (i = 0; i < source_length; ++i)
            source_path[prefix + i] = source_name[i] == '/' ? '\\' : source_name[i];
        source_path[prefix + source_length] = '\0';
        source = fopen(source_path, "rb");
        if (source == NULL) {
            fprintf(stderr, "%s: %s\n", source_path, strerror(errno));
            return "cannot open copy source";
        }
        if (!props.has_time) {
            if (_dos_getftime(fileno(source), &props.date, &props.time) != 0) {
                fclose(source);
                return "cannot read copy source modification time";
            }
            props.has_time = 1;
        }
    }

    descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL |
                      (binary ? O_BINARY : O_TEXT), S_IREAD | S_IWRITE);
    if (descriptor < 0) {
        int error_code = errno;
        if (source != NULL)
            fclose(source);
        return strerror(error_code);
    }
    file = fdopen(descriptor, binary ? "wb" : "wt");
    if (file == NULL) {
        close(descriptor);
        if (source != NULL)
            fclose(source);
        return "cannot open file stream";
    }
    if (source != NULL) {
        ok = copy_bytes(source, file);
        if (fclose(source) != 0)
            ok = 0;
    } else if (random)
        ok = write_random(file, count, seed);
    else if (binary)
        ok = fwrite(content, 1, hex_length, file) == hex_length;
    else
        ok = fputs(content, file) != EOF;
    if (fclose(file) != 0 || !ok)
        return source_name != NULL ? "cannot copy file" : "cannot write file";
    if (props.has_time && !set_modified_time(path, &props))
        return "cannot set file modification time";
    if (props.attributes != 0 &&
        _dos_setfileattr(path, props.attributes | _A_ARCH) != 0)
        return "cannot set file attributes";

    path[dir_length] = '\0';
    return NULL;
}

struct deletion {
    struct deletion *next;
    int directory;
    char *path;
};

static const char *queue_deletion(struct deletion **entries, const char *path,
                                  int directory)
{
    size_t size = strlen(path) + 1;
    struct deletion *entry = malloc(sizeof(*entry) + size);

    if (entry == NULL)
        return "out of memory";
    entry->path = (char *)(entry + 1);
    memcpy(entry->path, path, size);
    entry->directory = directory;
    entry->next = *entries;
    *entries = entry;
    return NULL;
}

static int delete_file(const char *path)
{
    unsigned attributes;

    if (unlink(path) == 0)
        return 0;
    if (_dos_getfileattr(path, &attributes) == 0 &&
        (attributes & (_A_RDONLY | _A_HIDDEN | _A_SYSTEM)) != 0 &&
        _dos_setfileattr(path, attributes & ~(_A_RDONLY | _A_HIDDEN | _A_SYSTEM)) == 0) {
        int error_code;

        if (unlink(path) == 0)
            return 0;
        error_code = errno;
        _dos_setfileattr(path, attributes);
        errno = error_code;
    }
    return -1;
}

static int delete_entry(const struct deletion *entry)
{
    struct stat info;

    if (stat(entry->path, &info) != 0)
        return errno == ENOENT ? 0 : -1;
    if (entry->directory && S_ISDIR(info.st_mode))
        return rmdir(entry->path);
    if (!entry->directory && S_ISREG(info.st_mode))
        return delete_file(entry->path);
    errno = EINVAL;
    return -1;
}

static int finish_deletion(struct deletion *entries, const char *destination,
                           int status)
{
    int apply = status == 0;

    while (entries != NULL) {
        struct deletion *entry = entries;
        entries = entry->next;
        if (apply && delete_entry(entry) != 0) {
            perror(entry->path);
            status = 1;
        }
        free(entry);
    }
    if (apply) {
        if (rmdir(destination) == 0) {
            printf("%s: destination directory removed\n", destination);
            return status;
        }
        perror(destination);
    }
    fprintf(stderr, "%s: destination directory was not removed\n", destination);
    return 1;
}

static int process_tree(FILE *input, const char *template_path,
                        const char *destination, int deleting)
{
    static char line[4096];
    char full_path[_MAX_PATH];
    size_t root_length = strlen(destination);
    unsigned long number = 0;
    const char *error;
    int result;
    int have_directory = 0;
    struct deletion *entries = NULL;

    strcpy(full_path, destination);
    full_path[root_length++] = '\\';

    while ((result = read_record(input, line, sizeof(line))) != 0) {
        char *path;
        int hidden;

        ++number;
        if (result < 0) {
            error = ferror(input) ? "template read failed" : "invalid or overlong line";
            goto invalid_record;
        }
        if (line[0] == '\0')
            continue;
        if (strncmp(line, "F ", 2) == 0) {
            if (!have_directory) {
                error = "F record requires a preceding D record";
                goto invalid_record;
            }
            if (deleting) {
                char *content;
                size_t length = strlen(full_path);

                error = file_destination(line + 2, full_path, sizeof(full_path), &content);
                if (error == NULL)
                    error = queue_deletion(&entries, full_path, 0);
                full_path[length] = '\0';
            } else {
                error = create_file(line + 2, full_path, sizeof(full_path), template_path);
            }
            if (error != NULL)
                goto invalid_record;
            continue;
        }
        if (strncmp(line, "D ", 2) != 0) {
            error = "expected D [hidden] path or F name content";
            goto invalid_record;
        }
        path = line + 2;
        hidden = strncmp(path, HIDDEN_PREFIX, sizeof(HIDDEN_PREFIX) - 1) == 0;
        if (hidden)
            path += sizeof(HIDDEN_PREFIX) - 1;
        if (!normalize_path(path)) {
            error = "invalid relative directory path";
            goto invalid_record;
        }
        if (strlen(path) >= sizeof(full_path) - root_length) {
            error = "destination path is too long";
            goto invalid_record;
        }
        strcpy(full_path + root_length, path);
        have_directory = 1;
        if (deleting) {
            error = queue_deletion(&entries, full_path, 1);
            if (error != NULL)
                goto invalid_record;
            continue;
        }
        if (mkdir(full_path) != 0) {
            fprintf(stderr, "%s:%lu: ", template_path, number);
            perror(full_path);
            return 1;
        }
        if (hidden) {
            unsigned error_code = _dos_setfileattr(full_path, _A_HIDDEN);

            if (error_code != 0) {
                fprintf(stderr, "%s:%lu: cannot set hidden attribute on %s"
                        " (DOS error %u)\n",
                        template_path, number, full_path, error_code);
                return 1;
            }
        }
    }
    return deleting ? finish_deletion(entries, destination, 0) : 0;

invalid_record:
    fprintf(stderr, "%s:%lu: %s\n", template_path, number, error);
    return deleting ? finish_deletion(entries, destination, 1) : 1;
}

int main(int argc, char **argv)
{
    FILE *input;
    char destination[_MAX_PATH];
    char template_path[_MAX_PATH];
    struct stat destination_info;
    int status = 1;
    int deleting = argc == 4 && stricmp(argv[1], "/d") == 0;

    if (argc != 3 && !deleting) {
        fputs("Usage: MKTREE [/d] template directory\n", stderr);
        return 1;
    }

    if (deleting)
        ++argv;

    if (_fullpath(template_path, argv[1], sizeof(template_path)) == NULL) {
        perror(argv[1]);
        return 1;
    }
    input = fopen(template_path, "rb");
    if (input == NULL) {
        perror(argv[1]);
        return 1;
    }
    if (_fullpath(destination, argv[2], sizeof(destination)) == NULL)
        perror(argv[2]);
    else if (strlen(destination) >= sizeof(destination) - 1)
        fprintf(stderr, "%s: destination path is too long\n", argv[2]);
    else if (deleting)
        status = process_tree(input, template_path, destination, 1);
    else if (stat(destination, &destination_info) == 0)
        fprintf(stderr, "%s: destination %s already exists\n", destination,
                S_ISDIR(destination_info.st_mode) ? "directory" : "file");
    else if (mkdir(destination) != 0)
        perror(destination);
    else
        status = process_tree(input, template_path, destination, 0);

    if (fclose(input) != 0) {
        perror(argv[1]);
        status = 1;
    }
    return status;
}
