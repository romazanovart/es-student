#include "stdio-text-protocol/stdio-text-protocol.h"

#include <stddef.h>
#include <stdio.h>
#include "pico/stdlib.h"

static char line[STDIO_TEXT_PROTOCOL_QUOTED_LINE_SIZE];
static uint32_t line_length;
static uint32_t overflow_length;
static bool skip_lf;
static command_t command;

static bool separator(char symbol)
{
    return symbol == ' ' || symbol == '\t';
}

static const command_t *finish_line(void)
{
    line[line_length] = '\0';
    command.name = NULL;
    command.argc = 0;
    command.truncated = overflow_length != 0;

    char *word = line;
    while (separator(*word))
    {
        word++;
    }

    if (*word != '\0')
    {
        command.name = word;

        while (*word != '\0')
        {
            while (*word != '\0' && !separator(*word))
            {
                word++;
            }

            if (*word == '\0')
            {
                break;
            }

            *word++ = '\0';
            while (separator(*word))
            {
                word++;
            }

            if (*word != '\0')
            {
                if (command.argc < STDIO_TEXT_PROTOCOL_MAX_ARGS)
                {
                    command.argv[command.argc++] = word;
                }
                else
                {
                    command.truncated = true;
                }
            }
        }
    }

    line_length = 0;
    overflow_length = 0;
    return command.name == NULL ? NULL : &command;
}

void stdio_text_protocol_init(void)
{
    line_length = 0;
    overflow_length = 0;
    skip_lf = false;
}

static bool read_quoted_word(char **read, char **write)
{
    ++*read;
    while (**read != '"' && **read != '\0')
    {
        if (**read == '\\')
        {
            ++*read;
            if (**read != '\\' && **read != '"')
            {
                return false;
            }
        }
        *(*write)++ = *(*read)++;
    }

    if (**read != '"')
    {
        return false;
    }
    ++*read;
    return **read == ' ' || **read == '\0';
}

static const command_t *finish_quoted(bool *invalid_quotes)
{
    line[line_length] = '\0';
    command = (command_t){.truncated = overflow_length != 0};
    line_length = 0;
    overflow_length = 0;
    if (command.truncated)
    {
        return &command;
    }

    char *read = line;
    char *write = line;
    while (*read == ' ')
    {
        ++read;
    }

    while (*read != '\0')
    {
        const char *word = write;
        if (command.name == NULL)
        {
            command.name = word;
        }
        else if (command.argc < STDIO_TEXT_PROTOCOL_QUOTED_MAX_ARGS)
        {
            command.argv[command.argc++] = word;
        }
        else
        {
            command.truncated = true;
            break;
        }

        if (*read == '"')
        {
            if (!read_quoted_word(&read, &write))
            {
                *invalid_quotes = true;
                return NULL;
            }
        }
        else
        {
            while (*read != ' ' && *read != '\0')
            {
                if (*read == '"')
                {
                    *invalid_quotes = true;
                    return NULL;
                }
                *write++ = *read++;
            }
        }

        while (*read == ' ')
        {
            ++read;
        }
        *write++ = '\0';
    }
    return command.name == NULL ? NULL : &command;
}

static const command_t *read_command(bool *invalid_quotes)
{
    uint32_t capacity = invalid_quotes ? sizeof line : STDIO_TEXT_PROTOCOL_LINE_SIZE;
    int input = getchar_timeout_us(0);
    if (input == PICO_ERROR_TIMEOUT)
    {
        return NULL;
    }

    char symbol = (char)input;
    if (skip_lf && symbol == '\n')
    {
        skip_lf = false;
        return NULL;
    }
    skip_lf = false;

    if (symbol == '\r' || symbol == '\n')
    {
        skip_lf = symbol == '\r';
        putchar('\n');
        return invalid_quotes ? finish_quoted(invalid_quotes) : finish_line();
    }

    if (symbol == '\b' || symbol == 0x7f)
    {
        if (overflow_length > 0)
        {
            if (invalid_quotes)
                return NULL;
            overflow_length--;
            printf("\b \b");
        }
        else if (line_length > 0)
        {
            line_length--;
            printf("\b \b");
        }
        return NULL;
    }

    if (symbol >= 0x20 && symbol <= 0x7e)
    {
        putchar(symbol);
        if (line_length + 1 < capacity)
        {
            line[line_length++] = symbol;
        }
        else
        {
            overflow_length++;
        }
    }

    return NULL;
}

const command_t *stdio_text_protocol_handle(void)
{
    return read_command(NULL);
}

const command_t *stdio_text_protocol_handle_quoted(bool *invalid_quotes)
{
    *invalid_quotes = false;
    return read_command(invalid_quotes);
}
