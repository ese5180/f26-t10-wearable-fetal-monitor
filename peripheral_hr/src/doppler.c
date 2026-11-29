/* See doppler.h. */

#include "doppler.h"
#include "doppler_decode.h"

#include <errno.h>
#include <zephyr/devicetree.h>

/* Pins from the board overlay (zephyr,user doppler-wr-gpios/doppler-data-gpios) */
#if DT_NODE_HAS_PROP(DT_PATH(zephyr_user), doppler_wr_gpios) && \
	DT_NODE_HAS_PROP(DT_PATH(zephyr_user), doppler_data_gpios)
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <hal/nrf_gpiote.h>
#include <hal/nrf_timer.h>
#include <helpers/nrfx_gppi.h>
#include <errno.h>
#include <zephyr/sys/atomic.h>
#include <string.h>

/* Diagnostic only: TIMER4 is reserved by the accompanying overlay. */
static const struct gpio_dt_spec wr = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), doppler_wr_gpios);
static const struct gpio_dt_spec data = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), doppler_data_gpios);
static bool ready;
static nrfx_gppi_handle_t connection;
/* D3 (P0.29) drives D0 (P0.02) through an external jumper. */
#define CS_OUT 29u
#define CS_IN 2u
#define RX_SIZE 1024u
static uint8_t rx[RX_SIZE] __aligned(4);
static atomic_t latest, frames, transfers, bytes_total, errors;
static atomic_t last_bits, last_bytes;
static struct k_thread capture_thread;
K_THREAD_STACK_DEFINE(capture_stack, 1536);
static void capture(void *, void *, void *);
static uint32_t count_edges(void)
{
    NRF_TIMER4->TASKS_CAPTURE[0] = 1;
    return NRF_TIMER4->CC[0];
}
static bool wait_event(volatile uint32_t *event)
{
    for (unsigned i=0; i<100; i++) {
        if (*event) return true;
        k_sleep(K_MSEC(1));
    }
    return false;
}
static bool arm(void)
{
    NRF_SPIS2->EVENTS_ACQUIRED = 0;
    NRF_SPIS2->TASKS_ACQUIRE = 1;
    if (!wait_event(&NRF_SPIS2->EVENTS_ACQUIRED)) return false;
    NRF_SPIS2->RXD.PTR = (uint32_t)(uintptr_t)rx;
    NRF_SPIS2->RXD.MAXCNT = sizeof(rx);
    NRF_SPIS2->TXD.PTR = 0;
    NRF_SPIS2->TXD.MAXCNT = 0;
    NRF_SPIS2->EVENTS_END = 0;
    NRF_SPIS2->TASKS_RELEASE = 1;
    NRF_P0->OUTCLR = BIT(CS_OUT);
    return true;
}
static unsigned bit_at(unsigned i)
{
    return (rx[i/8] >> (7-i%8)) & 1u;
}
static unsigned word_at(unsigned i, unsigned n)
{
    unsigned w=0;
    while (n--) w=(w<<1)|bit_at(i++);
    return w;
}
static void decode_buffer(unsigned nbits)
{
    /* Search for 15 consecutive write headers. Last RAM nibble is not
     * used for BPM; only its header is required if DMA drops partial byte. */
    for (unsigned i=0; i+191<=nbits; ) {
        unsigned j;
        for (j=0; j<15; j++) {
            if (word_at(i+13*j,9) != (5u<<6 | (9u+j))) break;
        }
        if (j!=15) { i++; continue; }
        struct doppler_decoder d={0};
        uint8_t bpm=0;
        for (j=0; j<195; j++) {
            unsigned bit=i+j<nbits ? bit_at(i+j) : 0;
            if (doppler_feed(&d,j==0,bit,&bpm)) {
                atomic_inc(&frames);
                atomic_set(&latest,(atomic_val_t)((k_uptime_get_32()<<8)|bpm));
            }
        }
        i+=195;
    }
}
static void capture(void *a, void *b, void *c)
{
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
    uint32_t base=count_edges(), prev=base;
    unsigned quiet=0;
    if (!arm()) { atomic_inc(&errors); return; }
    for (;;) {
        k_sleep(K_MSEC(1));
        uint32_t now=count_edges();
        if (now!=prev) quiet=0;
        else if (now!=base) quiet++;
        prev=now;
        if (quiet<2 && now-base < (RX_SIZE-16)*8) continue;
        NRF_P0->OUTSET=BIT(CS_OUT);
        if (!wait_event(&NRF_SPIS2->EVENTS_END)) {
            atomic_inc(&errors); return;
        }
        unsigned n=NRF_SPIS2->RXD.AMOUNT;
        atomic_inc(&transfers);
        atomic_add(&bytes_total,n);
        atomic_set(&last_bits,now-base);
        atomic_set(&last_bytes,n);
        if (n>RX_SIZE) n=RX_SIZE;
        decode_buffer(n*8);
        base=count_edges(); prev=base; quiet=0;
        if (!arm()) { atomic_inc(&errors); return; }
    }
}

int doppler_init(void)
{
    int err;
    if (!gpio_is_ready_dt(&wr) || !gpio_is_ready_dt(&data)) return -ENODEV;
    err = gpio_pin_configure_dt(&data, GPIO_INPUT);
    if (err) return err;
    err = gpio_pin_configure_dt(&wr, GPIO_INPUT);
    if (err) return err;
    /* Ask Zephyr to allocate a dedicated GPIOTE IN channel. No callback. */
    err = gpio_pin_interrupt_configure_dt(&wr, GPIO_INT_EDGE_RISING);
    if (err) return err;
    unsigned int ch;
    for (ch = 0; ch < 8; ++ch) {
        uint32_t c = NRF_GPIOTE->CONFIG[ch];
        if ((c & GPIOTE_CONFIG_MODE_Msk) == (GPIOTE_CONFIG_MODE_Event << GPIOTE_CONFIG_MODE_Pos) &&
            ((c & GPIOTE_CONFIG_PSEL_Msk) >> GPIOTE_CONFIG_PSEL_Pos) == wr.pin &&
            ((c & GPIOTE_CONFIG_PORT_Msk) >> GPIOTE_CONFIG_PORT_Pos) == 0 &&
            ((c & GPIOTE_CONFIG_POLARITY_Msk) >> GPIOTE_CONFIG_POLARITY_Pos) == GPIOTE_CONFIG_POLARITY_LoToHi) break;
    }
    if (ch == 8) {
        gpio_pin_interrupt_configure_dt(&wr, GPIO_INT_DISABLE);
        printk("DOPPLER HW: no dedicated GPIOTE channel\n");
        return -ENOTSUP;
    }
    /* Keep the event channel allocated, but suppress its CPU interrupt. */
    NRF_GPIOTE->INTENCLR = BIT(ch);
    NRF_GPIOTE->EVENTS_IN[ch] = 0;
    NRF_TIMER4->TASKS_STOP = 1;
    NRF_TIMER4->MODE = TIMER_MODE_MODE_Counter;
    NRF_TIMER4->BITMODE = TIMER_BITMODE_BITMODE_32Bit;
    NRF_TIMER4->TASKS_CLEAR = 1;
    err = nrfx_gppi_conn_alloc((uint32_t)(uintptr_t)&NRF_GPIOTE->EVENTS_IN[ch],
                               (uint32_t)(uintptr_t)&NRF_TIMER4->TASKS_COUNT,
                               &connection);
    if (err) {
        gpio_pin_interrupt_configure_dt(&wr, GPIO_INT_DISABLE);
        printk("DOPPLER HW: GPPI allocation failed: %d\n", err);
        return -EIO;
    }
    NRF_TIMER4->TASKS_START = 1;
    nrfx_gppi_conn_enable(connection);
    /* Raw SPIS2, mode 3: idle high, sample rising edge, MSB first.
     * MISO disconnected so the Doppler bus is never driven by SPIS. */
    NRF_P0->OUTSET = BIT(CS_OUT);
    NRF_P0->DIRSET = BIT(CS_OUT);
    NRF_P0->DIRCLR = BIT(CS_IN);
    NRF_P0->PIN_CNF[CS_IN] = 0;
    NRF_SPIS2->ENABLE = 0;
    NRF_SPIS2->PSEL.SCK = wr.pin;
    NRF_SPIS2->PSEL.MOSI = data.pin;
    NRF_SPIS2->PSEL.MISO = 0xffffffffu;
    NRF_SPIS2->PSEL.CSN = CS_IN;
    NRF_SPIS2->CONFIG = (SPIS_CONFIG_CPOL_ActiveLow << SPIS_CONFIG_CPOL_Pos) |
                        (SPIS_CONFIG_CPHA_Trailing << SPIS_CONFIG_CPHA_Pos);
    NRF_SPIS2->SHORTS = 0;
    NRF_SPIS2->INTENCLR = 0xffffffffu;
    NRF_SPIS2->ENABLE = SPIS_ENABLE_ENABLE_Enabled;
    ready = true;
    k_thread_create(&capture_thread,capture_stack,K_THREAD_STACK_SIZEOF(capture_stack),
                    capture,NULL,NULL,NULL, K_PRIO_PREEMPT(2),0,K_NO_WAIT);
    printk("DOPPLER HW: GPIOTE channel %u -> TIMER4 COUNT ready\n", ch);
    return 0;
}

int doppler_measure(struct doppler_sample *s)
{
    if (!ready) return -ENODEV;
    /* Capture thread owns CC[0]; use CC[1] here to avoid a race. */
    NRF_TIMER4->TASKS_CAPTURE[1] = 1;
    uint32_t v=(uint32_t)atomic_get(&latest);
    uint32_t age=(k_uptime_get_32()-(v>>8))&0xffffff;
    s->bpm=age>1000 ? 0 : (uint8_t)v;
    s->edges=NRF_TIMER4->CC[1];
    s->transfers=(uint32_t)atomic_get(&transfers);
    s->bytes=(uint32_t)atomic_get(&bytes_total);
    s->last_bits=(uint32_t)atomic_get(&last_bits);
    s->last_bytes=(uint32_t)atomic_get(&last_bytes);
    s->frames=(uint32_t)atomic_get(&frames);
    s->errors=(uint32_t)atomic_get(&errors);
    return 0;
}

#else /* no Doppler pins on this board */

int doppler_init(void)
{
    return -ENOTSUP;
}

int doppler_measure(struct doppler_sample *s)
{
    return -ENODEV;
}

#endif
