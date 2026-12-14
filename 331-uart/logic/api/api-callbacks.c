#include "api/api-commands.h"
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "firmware.h"
#include "device/device.h"
#include "systime/systime.h"
#include "profiling/profiling.h"
#include "led-task/led-task.h"
#include "button-task/button-task.h"
#include "pi-task/pi-task.h"
#include "edge-task/edge-task.h"
#include "uart-task/uart-task.h"
#include "block-task/block-task.h"

static bool parse_u32(const char *text, uint32_t *result)
{
    if (*text == '\0') return false;
    for (const char *p = text; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') return false;
    }
    errno = 0;
    char *end;
    unsigned long value = strtoul(text, &end, 10);
    if (errno == ERANGE || *end != '\0' || value > UINT32_MAX) return false;
    *result = (uint32_t)value;
    return true;
}

static void cmd_info(const command_t *command)
{
    (void)command;
    device_info_t info;
    device_get_info(&info);
    printf("name: %s\nversion: %s\nproject: %s\nrepo: %s\n",
           FIRMWARE_NAME, FIRMWARE_VERSION, FIRMWARE_PROJECT, FIRMWARE_REPO);
    printf("board: %s\nserial: %s\n", info.board, info.serial);
    printf("chip: manufacturer 0x%03x, part 0x%04x, revision %u\n",
           (unsigned)info.manufacturer, (unsigned)info.part, (unsigned)info.revision);
    printf("pico-sdk: %s\n", info.sdk_version);
}
static void cmd_uptime(const command_t *command)
{
    (void)command;
    printf("uptime: %llu ms\n", (unsigned long long)systime_ms());
}
static void led_reply(void)
{
    const char *state = "off";
    switch (led_task_get_state()) {
    case LED_STATE_OFF: state = "off"; break;
    case LED_STATE_ON: state = "on"; break;
    case LED_STATE_BLINK: state = "blink"; break;
    }
    printf("led: %s, period %u ms\n", state, (unsigned)led_task_get_period_ms());
}
static void cmd_led_enable(const command_t *command)
{
    (void)command;
    led_task_set_state(LED_STATE_ON);
    led_reply();
}
static void cmd_led_disable(const command_t *command)
{
    (void)command;
    led_task_set_state(LED_STATE_OFF);
    led_reply();
}
static void cmd_led_blink(const command_t *command)
{
    (void)command;
    led_task_set_state(LED_STATE_BLINK);
    led_reply();
}
static void cmd_led_period(const command_t *command)
{
    uint32_t period;
    if (command->argc != 1 || !parse_u32(command->argv[0], &period)) {
        printf("error: usage led_period <period_ms>\n");
        return;
    }
    if (!led_task_set_period_ms(period)) {
        printf("error: period_ms must be greater than 0\n");
        return;
    }
    led_reply();
}
static void cmd_button(const command_t *command)
{
    (void)command;
    printf("button: %s, presses %u\n", button_task_is_pressed() ? "pressed" : "released",
           (unsigned)button_task_get_press_count());
}
static void cmd_pi_start(const command_t *command)
{
    uint32_t terms = 1000000;
    if (command->argc > 1 || (command->argc == 1 && !parse_u32(command->argv[0], &terms))) {
        printf("error: usage pi_start [<terms>]\n");
        return;
    }
    if (terms == 0) {
        printf("error: terms must be greater than 0\n");
        return;
    }
    if (!pi_task_start(terms)) {
        printf("error: pi is busy\n");
        return;
    }
    printf("pi: started, %u terms\n", (unsigned)terms);
}
static void cmd_pi(const command_t *command)
{
    (void)command;
    pi_result_t result;
    pi_task_get_result(&result);
    switch (result.state) {
    case PI_NOT_STARTED: printf("pi: not started\n"); break;
    case PI_RUNNING: printf("pi: running\n"); break;
    case PI_READY: printf("pi: %.9f in %llu ms\n", result.value, (unsigned long long)result.elapsed_ms); break;
    }
}
static void cmd_profiling(const command_t *command)
{
    (void)command;
#if PROFILING_ENABLED
    for (uint32_t i = 0; i < PROFILING_STOPWATCH_COUNT; ++i) {
        profiling_result_t result;
        if (profiling_get(i, &result)) {
            printf("%-10s count %u mean %.2f us max %u us\n", result.name,
                   (unsigned)result.count, result.mean_us, (unsigned)result.max_us);
        }
    }
#else
    printf("profiling is disabled in this build\n");
#endif
}
static void cmd_profiling_reset(const command_t *command)
{
    (void)command;
    profiling_reset();
    printf("profiling reset\n");
}


#define TEXT_MAX 32
#define BLOCK_SIZE UART_TASK_MAX
#define SCOPE_BAUD_MIN 9600
#define SCOPE_TEXT_MAX 4

static const uint8_t text_line[] = "0123456789ABCDEFGHIJKLMNOPQRSTUV";
static uint8_t tx_block[BLOCK_SIZE];
static bool block_irq;

static bool scope_active;
static uint32_t scope_baud;
static uint8_t scope_rx[SCOPE_TEXT_MAX];
static size_t scope_rx_size;
static uint32_t scope_errors;
static bool scope_rx_ready;
static const uint16_t *scope_samples;
static uint32_t scope_count;

static void print_bytes(const uint8_t *data, size_t size)
{
    for (size_t i = 0; i < size; ++i) {
        uint8_t byte = data[i];
        putchar(byte >= 0x20 && byte <= 0x7e ? byte : '.');
    }
}

static void print_errors(uint32_t errors)
{
    printf("err:");
    if (errors & PLATFORM_UART_FE) printf(" FE");
    if (errors & PLATFORM_UART_PE) printf(" PE");
    if (errors & PLATFORM_UART_BE) printf(" BE");
    if (errors & PLATFORM_UART_OE) printf(" OE");
    if (errors == 0) printf(" none");
    putchar('\n');
}

static bool uart_available(void)
{
    if (!scope_active && !uart_task_active()) return true;
    printf("error: uart is busy\n");
    return false;
}

static void print_edge(platform_line_mode_t mode, bool ok, uint32_t rise_us, uint32_t fall_us)
{
    const char *name = mode == PLATFORM_LINE_PUSH_PULL ? "pp" : "od";
    if (ok) {
        printf("edge %s: rise %.1f ms, fall %.1f ms\n", name, rise_us / 1000.0, fall_us / 1000.0);
    } else {
        printf("edge %s: timeout\n", name);
    }
}

static void cmd_edge(const command_t *command)
{
    if (command->argc != 1 ||
        (strcmp(command->argv[0], "pp") != 0 && strcmp(command->argv[0], "od") != 0)) {
        printf("error: usage edge pp|od\n");
        return;
    }
    platform_line_mode_t mode = strcmp(command->argv[0], "pp") == 0 ?
                                PLATFORM_LINE_PUSH_PULL : PLATFORM_LINE_OPEN_DRAIN;
    if (scope_active || !edge_task_start(mode, print_edge)) printf("error: edge is busy\n");
}

static void cmd_loop(const command_t *command)
{
    if (command->argc != 1 ||
        (strcmp(command->argv[0], "internal") != 0 && strcmp(command->argv[0], "pins") != 0)) {
        printf("error: usage loop internal|pins\n");
        return;
    }
    if (!uart_available()) return;
    platform_uart_loop_set(strcmp(command->argv[0], "internal") == 0);
    printf("loop: %s\n", command->argv[0]);
}

static void print_uart_reply(const char *prefix, const uint8_t *data, size_t size, uint32_t errors)
{
    printf("%s", prefix);
    print_bytes(data, size);
    putchar(' ');
    print_errors(errors);
}

static void print_echo(const uint8_t *data, size_t size, uint32_t errors)
{
    print_uart_reply("rx: ", data, size, errors);
}

static void print_link_back(const uint8_t *data, size_t size, uint32_t errors)
{
    print_uart_reply("1->0: ", data, size, errors);
}

static void print_link_forth(const uint8_t *data, size_t size, uint32_t errors)
{
    print_uart_reply("0->1: ", data, size, errors);
    if (size != 0) {
        uart_task_start(PLATFORM_UART1, PLATFORM_UART0, data, size, print_link_back);
    }
}

static void start_text(const command_t *command, platform_uart_t rx, uart_task_callback_t on_done)
{
    if (command->argc != 1) {
        printf("error: usage %s <text>\n", command->name);
        return;
    }
    size_t size = strlen(command->argv[0]);
    if (size > TEXT_MAX) {
        printf("error: text longer than 32\n");
        return;
    }
    if (uart_available()) {
        uart_task_start(PLATFORM_UART0, rx, (const uint8_t *)command->argv[0], size, on_done);
    }
}

static void cmd_echo(const command_t *command) { start_text(command, PLATFORM_UART0, print_echo); }
static void cmd_link(const command_t *command) { start_text(command, PLATFORM_UART1, print_link_forth); }

static void cmd_baud_shift(const command_t *command)
{
    if (command->argc != 1) {
        printf("error: usage baud_shift <percent>\n");
        return;
    }
    errno = 0;
    char *end;
    const char *text = command->argv[0];
    long percent = strtol(text, &end, 10);
    if (end == text || *end != '\0') {
        printf("error: usage baud_shift <percent>\n");
        return;
    }
    if (errno == ERANGE || percent < -50 || percent > 50) {
        printf("error: percent must be -50..50\n");
        return;
    }
    if (!uart_available()) return;
    uint32_t baud = platform_uart_baud_set(PLATFORM_UART1, PLATFORM_UART_BAUD * (100 + percent) / 100);
    printf("baud_shift: uart1 %u baud\n", (unsigned)baud);
}

static bool parse_parity(const char *text, platform_parity_t *result)
{
    if (strcmp(text, "none") == 0) *result = PLATFORM_PARITY_NONE;
    else if (strcmp(text, "even") == 0) *result = PLATFORM_PARITY_EVEN;
    else if (strcmp(text, "odd") == 0) *result = PLATFORM_PARITY_ODD;
    else return false;
    return true;
}

static void cmd_parity(const command_t *command)
{
    platform_parity_t p0;
    platform_parity_t p1;
    if (command->argc != 2 || !parse_parity(command->argv[0], &p0) ||
        !parse_parity(command->argv[1], &p1)) {
        printf("error: usage parity none|even|odd none|even|odd\n");
        return;
    }
    if (!uart_available()) return;
    platform_uart_parity_set(PLATFORM_UART0, p0);
    platform_uart_parity_set(PLATFORM_UART1, p1);
    printf("parity: uart0 %s, uart1 %s\n", command->argv[0], command->argv[1]);
}

static void print_text(const uint8_t *data, size_t size, uint32_t errors)
{
    printf("text: %u chars ", (unsigned)size);
    print_uart_reply("", data, size, errors);
}

static void cmd_text(const command_t *command)
{
    (void)command;
    if (uart_available()) {
        uart_task_start(PLATFORM_UART1, PLATFORM_UART0, text_line, sizeof(text_line) - 1, print_text);
    }
}

static void print_block(const uint8_t *data, size_t size, uint32_t errors)
{
    platform_uart_rx_irq_set(false);
    bool match = size > 0 && memcmp(tx_block, data, size) == 0;
    printf("block %s: %u/%u %s, ", block_irq ? "irq" : "poll",
           (unsigned)size, (unsigned)BLOCK_SIZE, match ? "match" : "mismatch");
    print_errors(errors);
}

static void cmd_block(const command_t *command)
{
    if (command->argc != 1 ||
        (strcmp(command->argv[0], "irq") != 0 && strcmp(command->argv[0], "poll") != 0)) {
        printf("error: usage block irq|poll\n");
        return;
    }
    if (!uart_available()) return;
    block_irq = strcmp(command->argv[0], "irq") == 0;
    for (size_t i = 0; i < sizeof(tx_block); ++i) tx_block[i] = (uint8_t)i;
    if (uart_task_start(PLATFORM_UART1, PLATFORM_UART0, tx_block, sizeof(tx_block), print_block)) {
        platform_uart_rx_irq_set(block_irq);
    }
}

static void set_scope_baud(uint32_t baud)
{
    platform_uart_baud_set(PLATFORM_UART0, baud);
    platform_uart_baud_set(PLATFORM_UART1, baud);
}

static void print_scope_when_ready(void)
{
    if (!scope_rx_ready || scope_samples == NULL) return;
    set_scope_baud(PLATFORM_UART_BAUD);
    printf("scope: %u samples, %u Hz, %u baud, uart1 ", (unsigned)scope_count,
           (unsigned)PLATFORM_SAMPLE_RATE_HZ, (unsigned)scope_baud);
    print_uart_reply("", scope_rx, scope_rx_size, scope_errors);
    for (uint32_t i = 0; i < scope_count; i += 16) {
        char line[16 * 6];
        size_t used = 0;
        for (uint32_t j = i; j < i + 16 && j < scope_count; ++j) {
            used += snprintf(line + used, sizeof(line) - used, "%s%u",
                             j == i ? "" : " ", (unsigned)scope_samples[j]);
        }
        puts(line);
    }
    puts("scope: end");
    scope_active = false;
}

static void scope_rx_done(const uint8_t *data, size_t size, uint32_t errors)
{
    scope_rx_size = size < sizeof(scope_rx) ? size : sizeof(scope_rx);
    memcpy(scope_rx, data, scope_rx_size);
    scope_errors = errors;
    scope_rx_ready = true;
    print_scope_when_ready();
}

static void scope_block_done(const uint16_t *samples, uint32_t count, uint32_t time_us)
{
    (void)time_us;
    scope_samples = samples;
    scope_count = count;
    print_scope_when_ready();
}

static void cmd_scope(const command_t *command)
{
    uint32_t baud;
    if (command->argc != 2 || !parse_u32(command->argv[0], &baud) ||
        baud < SCOPE_BAUD_MIN || baud > PLATFORM_UART_BAUD ||
        strlen(command->argv[1]) > SCOPE_TEXT_MAX) {
        printf("error: usage scope <baud> <text>\n");
        return;
    }
    if (!uart_available()) return;
    if (edge_task_active()) {
        printf("error: adc busy\n");
        return;
    }
    set_scope_baud(baud);
    if (!block_task_start(PLATFORM_BLOCK_MAX, scope_block_done)) {
        set_scope_baud(PLATFORM_UART_BAUD);
        printf("error: adc busy\n");
        return;
    }

    scope_active = true;
    scope_rx_ready = false;
    scope_samples = NULL;
    scope_baud = baud;
    uart_task_start(PLATFORM_UART0, PLATFORM_UART1, (const uint8_t *)command->argv[1],
                    strlen(command->argv[1]), scope_rx_done);
}

const api_command_t api_commands[] = {
    {"edge", "measure RC line rise and fall: edge pp|od", cmd_edge},
    {"loop", "UART0 loopback: loop internal|pins", cmd_loop},
    {"echo", "text through UART0 and back: echo <text>", cmd_echo},
    {"link", "text from UART0 to UART1 and back: link <text>", cmd_link},
    {"baud_shift", "shift UART1 baud rate: baud_shift <percent>", cmd_baud_shift},
    {"text", "32 characters from UART1 to UART0", cmd_text},
    {"parity", "parity of UART0 and UART1: parity <rx> <tx>", cmd_parity},
    {"block", "64 bytes from UART1 to UART0: block irq|poll", cmd_block},
    {"scope", "UART0 line on ADC: scope <baud> <text>", cmd_scope},
    {"info", "device passport", cmd_info},
    {"uptime", "time since reset", cmd_uptime},
    {"led_enable", "turn LED on", cmd_led_enable},
    {"led_disable", "turn LED off", cmd_led_disable},
    {"led_blink", "blink LED", cmd_led_blink},
    {"led_period", "set blink period: led_period <period_ms>", cmd_led_period},
    {"button", "button state and press count", cmd_button},
    {"pi_start", "start pi calculation: pi_start [<terms>]", cmd_pi_start},
    {"pi", "pi calculation state and result", cmd_pi},
    {"profiling", "stopwatch results", cmd_profiling},
    {"profiling_reset", "reset stopwatch results", cmd_profiling_reset},
};
const uint32_t api_command_count = sizeof(api_commands) / sizeof(api_commands[0]);
