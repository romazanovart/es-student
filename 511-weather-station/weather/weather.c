#include "weather/weather.h"

#include "bme280-driver.h"

static weather_sample_t sample;
static bool available;

static weather_sample_t to_weather_sample(const bme280_sample_t *raw)
{
    bool negative = raw->temperature_centi_c < 0;
    uint32_t centi = (uint32_t)raw->temperature_centi_c;
    uint32_t deci = ((negative ? 0u - centi : centi) + 5u) / 10u;

    return (weather_sample_t){
        .temperature_deci_c = negative ? -(int32_t)deci : (int32_t)deci,
        .pressure_mm_hg = (raw->pressure_pa * 1000u + 66661u) / 133322u,
        .humidity_deci_pct = raw->humidity_milli_pct / 100u + (raw->humidity_milli_pct % 100u >= 50u),
    };
}

void weather_poll(bme280_t *sensor)
{
    if (!available && bme280_init(sensor) != BME280_OK)
        return;

    bme280_sample_t raw;
    available = bme280_measure(sensor, &raw) == BME280_OK;
    if (available)
        sample = to_weather_sample(&raw);
}

const weather_sample_t *weather_get(void)
{
    return available ? &sample : NULL;
}
