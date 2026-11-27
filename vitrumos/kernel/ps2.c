/* ============================================================
 * VitrumOS - PS/2 keyboard (set 1) + PS/2 mouse
 * ============================================================ */
#include "ps2.h"
#include "io.h"
#include "serial.h"
#include "gfx.h"

#define PS2_DATA   0x60
#define PS2_STATUS 0x64
#define PS2_CMD    0x64

/* ---------- controller helpers ---------- */
static int ps2_wait_write(void)
{
    for (int i = 0; i < 200000; i++)
        if (!(inb(PS2_STATUS) & 0x02))
            return 1;
    return 0;
}

static int ps2_wait_read(void)
{
    for (int i = 0; i < 200000; i++)
        if (inb(PS2_STATUS) & 0x01)
            return 1;
    return 0;
}

static void ps2_write_cmd(uint8_t c)
{
    ps2_wait_write();
    outb(PS2_CMD, c);
}

static void ps2_write_data(uint8_t d)
{
    ps2_wait_write();
    outb(PS2_DATA, d);
}

static uint8_t ps2_read_data(void)
{
    ps2_wait_read();
    return inb(PS2_DATA);
}

static void ps2_flush(void)
{
    for (int i = 0; i < 64 && (inb(PS2_STATUS) & 0x01); i++)
        (void)inb(PS2_DATA);
}

/* drop queued bytes that came from the auxiliary (mouse) port only, so a
 * pending keyboard scancode is left for kbd_irq */
static void ps2_flush_aux(void)
{
    for (int i = 0; i < 32; i++) {
        uint8_t st = inb(PS2_STATUS);
        if (!(st & 0x01) || !(st & 0x20))
            break;
        (void)inb(PS2_DATA);
    }
}

/* read one byte with a bounded spin (no timers: IRQs may be off) */
static int ps2_poll(uint8_t *out)
{
    for (int i = 0; i < 400000; i++)
        if (inb(PS2_STATUS) & 0x01) {
            *out = inb(PS2_DATA);
            return 1;
        }
    return 0;
}

/* ============================================================
 * Keyboard
 * ============================================================ */
static const char kbd_map[128] = {
    0, 27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
    0, '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,
    '*', 0, ' ', 0,
};

static const char kbd_map_shift[128] = {
    0, 27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',
    0, '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0,
    '*', 0, ' ', 0,
};

static volatile uint8_t kb_buf[256];
static volatile uint16_t kb_head, kb_tail;
static volatile uint32_t kb_events;
static int shift_down;
static int ctrl_down;

static void kb_push(char c)
{
    uint16_t next = (uint16_t)((kb_head + 1) & 0xFF);
    if (next != kb_tail) {
        kb_buf[kb_head] = (uint8_t)c;
        kb_head = next;
        kb_events++;
    }
}

void kbd_irq(void)
{
    uint8_t st = inb(PS2_STATUS);
    if (!(st & 0x01) || (st & 0x20)) /* no data or aux data */
        return;
    uint8_t sc = inb(PS2_DATA);

    if (sc == 0xE0) /* extended prefix: ignore next */
        return;
    if (sc == 0xFA) /* ACK */
        return;

    if (sc & 0x80) { /* break (release) */
        uint8_t mk = (uint8_t)(sc & 0x7F);
        if (mk == 0x2A || mk == 0x36)
            shift_down = 0;
        if (mk == 0x1D)
            ctrl_down = 0;
        return;
    }

    if (sc == 0x2A || sc == 0x36) {
        shift_down = 1;
        return;
    }
    if (sc == 0x1D) {
        ctrl_down = 1;
        return;
    }

    char c = shift_down ? kbd_map_shift[sc] : kbd_map[sc];
    if (c)
        kb_push(c);
    (void)ctrl_down;
}

int kbd_getc(void)
{
    if (kb_tail == kb_head)
        return -1;
    int c = kb_buf[kb_tail];
    kb_tail = (uint16_t)((kb_tail + 1) & 0xFF);
    return c;
}

uint32_t kbd_events(void) { return kb_events; }

void kbd_init(void)
{
    ps2_flush();
    ps2_write_cmd(0xAE); /* enable keyboard interface */
    ps2_write_data(0xF4); /* enable scanning */
    ps2_wait_read();
    (void)ps2_read_data(); /* ACK */
    ps2_flush();
    kb_head = kb_tail = 0;
}

/* ============================================================
 * Mouse
 *
 * Frame format depends on the device: classic PS/2 sends 3 bytes,
 * an IntelliMouse (wheel) sends 4. VMware/BIOS inits leave the
 * virtual mouse in whichever mode they like, so we reset the
 * device ourselves and query its id to know the frame length.
 * Paranoia matters here: one stray byte (0xFA ACK, 0xAA self-test,
 * 0xFE resend) shifts the stream and the cursor starts jumping to
 * a screen edge, so such bytes are rejected at packet start.
 * ============================================================ */
static uint8_t pkt[4];
static int pkt_idx;
static int pkt_len = 3;
static int mx = 512, my = 384;
static int buttons;
static volatile uint32_t packets;
static volatile uint32_t resyncs;
static int log_left = 5;

static void mouse_feed(uint8_t b)
{
    if (pkt_idx == 0) {
        /* device replies must never start a movement packet */
        if (b == 0xFA || b == 0xAA || b == 0xFE) {
            resyncs++;
            return;
        }
        if (!(b & 0x08)) { /* bit 3 always set in a control byte */
            resyncs++;
            return;
        }
    }
    pkt[pkt_idx++] = b;
    if (pkt_idx < pkt_len)
        return;
    pkt_idx = 0;

    uint8_t flags = pkt[0];
    if (flags & 0xC0) /* overflow: deltas unreliable, frame was valid */
        return;

    int dx = pkt[1];
    int dy = pkt[2];
    if (flags & 0x10)
        dx -= 256;
    if (flags & 0x20)
        dy -= 256;

    mx += dx;
    my -= dy; /* PS/2 y is up, screen y is down */

    int w = (int)gfx_w(), h = (int)gfx_h();
    if (mx < 0)
        mx = 0;
    if (my < 0)
        my = 0;
    if (mx > w - 1)
        mx = w - 1;
    if (my > h - 1)
        my = h - 1;

    buttons = flags & 0x07;
    packets++;

    if (log_left > 0 || (resyncs && resyncs % 100u == 0)) {
        log_left = 0;
        serial_puts("mouse dx=");
        serial_dec((uint32_t)pkt[1]);
        serial_puts(" dy=");
        serial_dec((uint32_t)pkt[2]);
        serial_puts(" resync=");
        serial_dec(resyncs);
        serial_puts("\n");
    }
}

void mouse_irq(void)
{
    uint8_t st = inb(PS2_STATUS);
    if (!(st & 0x01) || !(st & 0x20)) /* not aux data */
        return;
    mouse_feed(inb(PS2_DATA));
}

/* Safety net for hosts where IRQ12 is coalesced or lost: drain any mouse
 * byte that is already waiting. Both paths feed the same state machine. */
static void mouse_poll(void)
{
    for (int i = 0; i < 16; i++) {
        uint8_t st = inb(PS2_STATUS);
        if (!(st & 0x01) || !(st & 0x20))
            break;
        mouse_feed(inb(PS2_DATA));
    }
}

void mouse_get(int *x, int *y, int *btn)
{
    mouse_poll();
    *x = mx;
    *y = my;
    *btn = buttons;
}

uint32_t mouse_packets(void) { return packets; }
uint32_t mouse_resyncs(void) { return resyncs; }

void mouse_init(void)
{
    uint8_t b;

    ps2_flush();
    ps2_write_cmd(0xA8); /* enable aux device */

    ps2_write_cmd(0x20); /* read config byte */
    uint8_t cfg = ps2_read_data();
    cfg |= 0x02;  /* enable IRQ12 */
    cfg &= (uint8_t)~0x20; /* enable aux clock */
    ps2_write_cmd(0x60);
    ps2_write_data(cfg);

    /* hard reset: after this the mouse is in classic 3-byte mode no matter
     * what the BIOS/VM left it in, and its reply bytes are drained here
     * instead of polluting the movement stream later.
     * reply: 0xFA (ACK), 0xAA (self-test ok), 0x00 (device id) */
    ps2_write_cmd(0xD4);
    ps2_write_data(0xFF);
    int saw_bat = 0;
    for (int i = 0; i < 4; i++) {
        if (!ps2_poll(&b))
            break;
        if (b == 0xAA) {
            saw_bat = 1;
            continue;
        }
        if (saw_bat)
            break; /* device id */
    }

    /* ask for the id explicitly (0x00 = 3-byte, 0x03 = IntelliMouse 4-byte) */
    pkt_len = 3;
    ps2_write_cmd(0xD4);
    ps2_write_data(0xF2);
    uint8_t id = 0;
    if (ps2_poll(&b) && b == 0xFA && ps2_poll(&id) && id == 0x03)
        pkt_len = 4;
    serial_puts("mouse id=");
    serial_dec(id);
    serial_puts(" pkt=");
    serial_dec(pkt_len == 4 ? 4u : 3u);

    /* defaults, then enable data reporting */
    ps2_write_cmd(0xD4);
    ps2_write_data(0xF6);
    (void)ps2_poll(&b); /* ACK */
    ps2_write_cmd(0xD4);
    ps2_write_data(0xF4);
    (void)ps2_poll(&b); /* ACK */

    serial_puts("\n");

    pkt_idx = 0;
    packets = 0;
    resyncs = 0;
    buttons = 0;
    mx = (int)gfx_w() / 2;
    my = (int)gfx_h() / 2;
    ps2_flush_aux();
}
