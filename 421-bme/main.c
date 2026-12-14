#include "api/api.h"
#include "logic.h"
#include "platform/platform.h"

int main(void)
{
    platform_init();
    stdio_text_protocol_init();

    while (1)
    {
        api_handle(stdio_text_protocol_handle());
        logic_handle();
    }
}
