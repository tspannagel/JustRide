#include "evbus.h"

#include <stdatomic.h>

#include "freertos/queue.h"

#define EVBUS_LEN 32

// Slots sensor data may not use: a new value comes every second anyway, but a lost "stop" tap
// or "trainer lost" never comes again
#define EVBUS_RESERVED 12

static QueueHandle_t s_q;
static atomic_uint s_dropped;

void evbus_init(void) { s_q = xQueueCreate(EVBUS_LEN, sizeof(evt_t)); }

bool evbus_post(const evt_t *e)
{
    bool room = e->type != EVT_METRICS || uxQueueSpacesAvailable(s_q) > EVBUS_RESERVED;
    if (room && xQueueSend(s_q, e, 0) == pdTRUE) {
        return true;
    }
    atomic_fetch_add(&s_dropped, 1);
    return false;
}

uint32_t evbus_dropped(void) { return atomic_load(&s_dropped); }

bool evbus_get(evt_t *e, TickType_t wait) { return xQueueReceive(s_q, e, wait) == pdTRUE; }
