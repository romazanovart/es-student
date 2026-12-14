#include "api-callbacks.h"
#include "api/api.h"
#include "api/api-commands.h"
#include "api-parser/api-parser.h"
#include "weather/weather.h"

#include <inttypes.h>
#include <stdio.h>

static void version(const command_t *command)
{
    puts(command->argc ? "ERR_ARGS" : "OK 511-weather-station");
}

static void measure(const command_t *command)
{
    if (command->argc) {
        puts("ERR_ARGS");
        return;
    }

    const weather_sample_t *sample = weather_get();
    if (!sample) {
        puts("ERR_SENSOR");
        return;
    }

    int32_t temp = sample->temperature_deci_c;
    uint32_t magnitude = temp < 0 ? -temp : temp;
    uint32_t humidity = sample->humidity_deci_pct;
    printf("OK %s%" PRIu32 ".%" PRIu32 " C, %" PRIu32 " mm Hg, %" PRIu32 ".%" PRIu32 " %%RH\n",
           temp < 0 ? "-" : "", magnitude / 10, magnitude % 10, sample->pressure_mm_hg,
           humidity / 10, humidity % 10);
}

static void time_set(const command_t *command)
{
    clock_datetime_t date;
    puts(api_parse_datetime(command, &date) && clock_set(&date) ? "OK" : "ERR_ARGS");
}

const api_command_t api_commands[] = {
    {"version", "project name", version},
    {"measure", "temperature, pressure, humidity", measure},
    {"time_set", "YYYY-MM-DD HH:MM:SS", time_set},
};

const uint32_t api_command_count = sizeof api_commands / sizeof api_commands[0];

void api_poll(void)
{
    bool invalid;
    const command_t *command = stdio_text_protocol_handle_quoted(&invalid);
    if (invalid || (command && command->truncated))
        puts("ERR_ARGS");
    else if (command)
        api_handle(command);
}
