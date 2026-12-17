#include <drivers/keyboard.h>
#include <arch/i386/io.h>
#include <arch/i386/pic.h>
#include <arch/i386/idt.h>
#include <kernel/sync.h>

static const char scancode_ascii_lower[128] = {
    0,   27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0, /* Ctrl */
    'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
    0, /* Left Shift */
    '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/',
    0, /* Right Shift */
    '*',
    0, /* Alt */
    ' ', /* Space */
    0, /* CapsLock */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* F1 - F10 */
};

static const char scancode_ascii_upper[128] = {
    0,   27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0, /* Ctrl */
    'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',
    0, /* Left Shift */
    '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?',
    0, /* Right Shift */
    '*',
    0, /* Alt */
    ' ', /* Space */
    0, /* CapsLock */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* F1 - F10 */
};

#define KEY_QUEUE_SIZE 128

static key_event_t key_queue[KEY_QUEUE_SIZE];
static volatile int key_q_head = 0;
static volatile int key_q_tail = 0;

static volatile int shift_down = 0;
static volatile int ctrl_down = 0;
static volatile int alt_down = 0;
static volatile int caps_lock = 0;
static volatile int is_extended = 0;
static volatile int key_pressed_event = 0;

extern void keyboard_isr_wrapper(void);

int keyboard_is_ctrl_down(void) {
    return ctrl_down;
}

int keyboard_is_shift_down(void) {
    return shift_down;
}

int keyboard_is_alt_down(void) {
    return alt_down;
}

int keyboard_is_caps_lock(void) {
    return caps_lock;
}

void keyboard_flush(void) {
    uint32_t flags = irq_save();
    key_q_head = 0;
    key_q_tail = 0;
    key_pressed_event = 0;
    irq_restore(flags);
}

int keyboard_has_key(void) {
    return key_pressed_event;
}

void keyboard_clear_key(void) {
    uint32_t flags = irq_save();
    key_pressed_event = 0;
    key_q_head = 0;
    key_q_tail = 0;
    irq_restore(flags);
}

static void key_enqueue(const key_event_t* ev) {
    int next = (key_q_head + 1) % KEY_QUEUE_SIZE;
    if (next != key_q_tail) {
        key_queue[key_q_head] = *ev;
        key_q_head = next;
    }
}

int keyboard_poll_event(key_event_t* event) {
    if (!event) return 0;

    uint32_t flags = irq_save();
    if (key_q_head == key_q_tail) {
        irq_restore(flags);
        return 0;
    }

    *event = key_queue[key_q_tail];
    key_q_tail = (key_q_tail + 1) % KEY_QUEUE_SIZE;
    irq_restore(flags);
    return 1;
}

int keyboard_get_event(key_event_t* event) {
    return keyboard_poll_event(event);
}

static unsigned char translate_scancode(unsigned char code, int extended) {
    if (extended) {
        switch (code) {
            case 0x48: return KEY_UP_ARROW;
            case 0x50: return KEY_DOWN_ARROW;
            case 0x4B: return KEY_LEFT_ARROW;
            case 0x4D: return KEY_RIGHT_ARROW;
            case 0x47: return KEY_HOME;
            case 0x4F: return KEY_END;
            case 0x49: return KEY_PAGEUP;
            case 0x51: return KEY_PAGEDOWN;
            case 0x52: return KEY_INSERT;
            case 0x53: return KEY_DELETE;
            case 0x1C: return KEY_ENTER; // Numpad Enter
            case 0x35: return '/';       // Numpad '/'
            case 0x1D: return KEY_RCTRL;
            case 0x38: return KEY_RALT;
            default:   return 0;
        }
    }

    switch (code) {
        case 0x01: return KEY_ESCAPE;
        case 0x0E: return KEY_BACKSPACE;
        case 0x0F: return KEY_TAB;
        case 0x1C: return KEY_ENTER;
        case 0x1D: return KEY_LCTRL;
        case 0x2A: return KEY_LSHIFT;
        case 0x36: return KEY_RSHIFT;
        case 0x38: return KEY_LALT;
        case 0x39: return ' ';
        case 0x3A: return 0; // CapsLock (apenas alterna estado)
        case 0x3B: return KEY_F1;
        case 0x3C: return KEY_F2;
        case 0x3D: return KEY_F3;
        case 0x3E: return KEY_F4;
        case 0x3F: return KEY_F5;
        case 0x40: return KEY_F6;
        case 0x41: return KEY_F7;
        case 0x42: return KEY_F8;
        case 0x43: return KEY_F9;
        case 0x44: return KEY_F10;
        case 0x57: return KEY_F11;
        case 0x58: return KEY_F12;
        default:
            if (code < sizeof(scancode_ascii_lower)) {
                int use_upper = shift_down;
                char lower_c = scancode_ascii_lower[code];
                if (caps_lock && lower_c >= 'a' && lower_c <= 'z') {
                    use_upper = !use_upper;
                }
                return use_upper ? (unsigned char)scancode_ascii_upper[code]
                                 : (unsigned char)scancode_ascii_lower[code];
            }
            return 0;
    }
}

void keyboard_handler_c(void) {
    unsigned char status = inb(0x64);
    if (!(status & 0x01)) {
        pic_send_eoi(1);
        return;
    }
    if (status & 0x20) {
        // Dado pertencente a porta auxiliar PS/2 (Mouse / TouchPad): deixa para IRQ 12
        pic_send_eoi(1);
        return;
    }

    unsigned char raw_scancode = inb(0x60);

    if (raw_scancode == 0xE0) {
        is_extended = 1;
        pic_send_eoi(1);
        return;
    }

    // Ignora prefixo 0xE1 (Pause/Break)
    if (raw_scancode == 0xE1) {
        pic_send_eoi(1);
        return;
    }

    int is_release = (raw_scancode & 0x80) ? 1 : 0;
    unsigned char code = raw_scancode & 0x7F;
    int ext = is_extended;
    is_extended = 0;

    // Atualiza modificadores
    if (!ext) {
        if (code == 0x2A || code == 0x36) {
            shift_down = !is_release;
        } else if (code == 0x1D) {
            ctrl_down = !is_release;
        } else if (code == 0x38) {
            alt_down = !is_release;
        } else if (code == 0x3A && !is_release) {
            caps_lock = !caps_lock;
        }
    } else {
        if (code == 0x1D) {
            ctrl_down = !is_release;
        } else if (code == 0x38) {
            alt_down = !is_release;
        }
    }

    unsigned char translated = translate_scancode(code, ext);

    if (!is_release && translated != 0) {
        key_pressed_event = 1;
    }

    if (translated != 0) {
        key_event_t ev;
        ev.pressed  = is_release ? 0 : 1;
        ev.key      = translated;
        ev.scancode = code;
        ev.extended = ext;
        ev.ctrl     = ctrl_down;
        ev.shift    = shift_down;
        ev.alt      = alt_down;
        key_enqueue(&ev);
    }

    pic_send_eoi(1);
}

void keyboard_init(void) {
    key_q_head = 0;
    key_q_tail = 0;
    key_pressed_event = 0;
    shift_down = 0;
    ctrl_down = 0;
    alt_down = 0;
    caps_lock = 0;
    is_extended = 0;

    idt_set_gate(33, (unsigned int)keyboard_isr_wrapper);
}
