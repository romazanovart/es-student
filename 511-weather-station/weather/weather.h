#pragma once

#include <stdint.h>

typedef struct
{
    int32_t temperature_deci_c;
    uint32_t pressure_mm_hg;
    uint32_t humidity_deci_pct;
} weather_sample_t;

struct bme280;
void weather_poll(struct bme280 *sensor);
const weather_sample_t *weather_get(void);
