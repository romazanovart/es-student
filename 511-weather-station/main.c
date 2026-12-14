#include "platform/platform.h"
#include "middleware/middleware.h"
#include "api-callbacks.h"
#include "stdio-text-protocol/stdio-text-protocol.h"
#include "clock/clock.h"
#include "ui/ui.h"

static void draw_clock(const ui_t *ui)
{
    clock_datetime_t current;
    if (clock_get(&current)) {
        char date[24], time[12];
        clock_format(&current, date, sizeof date, time, sizeof time);
        ui_draw_clock(ui, date, time);
    }
}

int main(void)
{
    middleware_t *station = middleware_init(platform_init());
    clock_init(&station->time);
    stdio_text_protocol_init();

    ui_t ui;
    bool screen = ui_init(&ui, &station->display, "romazanovart");
    uint64_t next = 0;
    while (1) {
        uint64_t now = station->time.now_ms(station->time.context);
        if (now >= next) {
            next = now + 1000;
            weather_poll(&station->sensor);
            if (screen) {
                ui_draw_measurements(&ui, weather_get());
                draw_clock(&ui);
            }
        }
        api_poll();
    }
}
