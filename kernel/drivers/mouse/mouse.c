#include <drivers/mouse.h>
#include <drivers/fb.h>
#include <drivers/serial.h>
#include <arch/i386/io.h>
#include <arch/i386/pic.h>
#include <arch/i386/idt.h>
#include <arch/i386/timer.h>
#include <kernel/sync.h>

#define MOUSE_QUEUE_SIZE 64

// Constantes do protocolo Synaptics TouchPad (PS/2 Aux)
#define SYN_MAGIC_BYTE          0x47
#define SYN_PRESSURE_TOUCH      30
#define SYN_PRESSURE_RELEASE    20
#define SYN_EDGE_SCROLL_X       5050
#define SYN_TAP_MAX_TICKS       24   // ~240 ms a 100 Hz
#define SYN_TAP_MAX_DIST        180
#define SYN_TAP_PULSE_TICKS     8    // ~80 ms de clique sintetizado

static mouse_device_type_t device_type = MOUSE_TYPE_NONE;
static int has_wheel = 0;
static int use_synaptics_abs = 0;
static uint8_t tp_major = 0;
static uint8_t tp_minor = 0;
static uint8_t tp_model = 0;
static uint32_t tp_caps = 0;

static int tap_to_click_enabled = 1;
static int mouse_sensitivity = 3; // 1..5 (3 = padrao equilibrado)

static int mouse_cycle = 0;
static unsigned char mouse_packet[6];
static mouse_state_t cur_mouse_state;
static volatile int pending_scroll_delta = 0;

static int mouse_bound_min_x = 0;
static int mouse_bound_max_x = 1023;
static int mouse_bound_min_y = 0;
static int mouse_bound_max_y = 767;

// Estado interno do TouchPad Synaptics (modo absoluto -> delta relativo suave + tap + edge scroll)
static int syn_finger_down = 0;
static int syn_last_x = 0;
static int syn_last_y = 0;
static int syn_touch_start_x = 0;
static int syn_touch_start_y = 0;
static uint32_t syn_touch_start_tick = 0;
static int syn_max_move_dist = 0;
static int syn_edge_scrolling = 0;
static int syn_edge_scroll_accum = 0;
static uint32_t syn_tap_release_tick = 0;

// Ring buffer de eventos do mouse/touchpad
static mouse_event_t mouse_queue[MOUSE_QUEUE_SIZE];
static volatile int mouse_q_head = 0;
static volatile int mouse_q_tail = 0;

extern void mouse_isr_wrapper(void);

static inline int abs_i(int v) {
    return v < 0 ? -v : v;
}

static int mouse_wait_write(void) {
    int timeout = 100000;
    while ((inb(0x64) & 0x02) && --timeout) {
        io_wait();
    }
    return timeout > 0 ? 0 : -1;
}

static int mouse_wait_read(void) {
    int timeout = 100000;
    while (!(inb(0x64) & 0x01) && --timeout) {
        io_wait();
    }
    return timeout > 0 ? 0 : -1;
}

static int mouse_write(unsigned char val) {
    if (mouse_wait_write() != 0) return -1;
    outb(0x64, 0xD4); // Direciona o proximo byte para a porta auxiliar PS/2
    if (mouse_wait_write() != 0) return -1;
    outb(0x60, val);
    return 0;
}

static int mouse_read_byte(unsigned char* out) {
    if (mouse_wait_read() != 0) return -1;
    *out = inb(0x60);
    return 0;
}

static int mouse_send_cmd_ack(unsigned char cmd) {
    if (mouse_write(cmd) != 0) return -1;
    unsigned char ack = 0;
    if (mouse_read_byte(&ack) != 0) return -1;
    return (ack == 0xFA) ? 0 : -1;
}

// Envia comando codificado de 8 bits no formato especial Synaptics (4x Set Resolution 0xE8)
static int synaptics_send_sliced_byte(unsigned char byte_val) {
    if (mouse_send_cmd_ack(0xE6) != 0) return -1; // Set Scaling 1:1 (reset sequence)
    for (int shift = 6; shift >= 0; shift -= 2) {
        unsigned char pair = (byte_val >> shift) & 0x03;
        if (mouse_send_cmd_ack(0xE8) != 0) return -1;
        if (mouse_send_cmd_ack(pair) != 0) return -1;
    }
    return 0;
}

// Consulta um comando de informacao Synaptics e le os 3 bytes de resposta via Status Request (0xE9)
static int synaptics_query(unsigned char query_cmd, unsigned char resp[3]) {
    if (synaptics_send_sliced_byte(query_cmd) != 0) return -1;
    if (mouse_send_cmd_ack(0xE9) != 0) return -1;
    if (mouse_read_byte(&resp[0]) != 0) return -1;
    if (mouse_read_byte(&resp[1]) != 0) return -1;
    if (mouse_read_byte(&resp[2]) != 0) return -1;
    return 0;
}

// Configura o mode byte do Synaptics (4x 0xE8 + Set Sample Rate 20 / 0x14)
static int synaptics_set_mode(unsigned char mode_byte) {
    if (synaptics_send_sliced_byte(mode_byte) != 0) return -1;
    if (mouse_send_cmd_ack(0xF3) != 0) return -1;
    if (mouse_send_cmd_ack(0x14) != 0) return -1; // Sample rate 20 confirma mode byte no Synaptics
    return 0;
}

static int probe_synaptics_touchpad(void) {
    unsigned char resp[3] = {0, 0, 0};
    if (synaptics_query(0x00, resp) != 0) {
        return 0;
    }

    // Assinatura oficial Synaptics: byte 1 == 0x47 ('G')
    if (resp[1] != SYN_MAGIC_BYTE) {
        return 0;
    }

    tp_minor = resp[0];
    tp_major = resp[2] & 0x0F;
    tp_model = (resp[2] >> 4) & 0x0F;

    // Consulta capacidades (query 0x02)
    unsigned char cap_resp[3] = {0, 0, 0};
    if (synaptics_query(0x02, cap_resp) == 0) {
        tp_caps = ((uint32_t)cap_resp[0] << 16) | ((uint32_t)cap_resp[1] << 8) | (uint32_t)cap_resp[2];
    }

    // Ativa Modo Absoluto (Bit 7 = Absolute, Bit 0 = W-mode se suportado)
    unsigned char mode = 0x80;
    if (tp_caps & 0x800000) { // Extended capabilities bit
        mode |= 0x01; // W-mode
    }

    if (synaptics_set_mode(mode) == 0) {
        use_synaptics_abs = 1;
        has_wheel = 1; // Suporta edge-scroll vertical na borda direita do touchpad
        klog("MOUSE", "Synaptics Laptop TouchPad detectado (Modo Absoluto 6-bytes + Tap-to-Click + Edge Scroll)");
    } else {
        use_synaptics_abs = 0;
        klog("MOUSE", "Synaptics Laptop TouchPad detectado (Fallback PS/2 Relativo)");
    }

    device_type = MOUSE_TYPE_SYNAPTICS_TOUCHPAD;
    return 1;
}

static int probe_alps_touchpad(void) {
    // Sequencia oficial E7 Report para TouchPads ALPS GlidePoint / DualPoint
    if (mouse_send_cmd_ack(0xE6) != 0) return 0;
    if (mouse_send_cmd_ack(0xE7) != 0) return 0;
    if (mouse_send_cmd_ack(0xE7) != 0) return 0;
    if (mouse_send_cmd_ack(0xE7) != 0) return 0;
    if (mouse_send_cmd_ack(0xE9) != 0) return 0;

    unsigned char e7[3] = {0, 0, 0};
    if (mouse_read_byte(&e7[0]) != 0) return 0;
    if (mouse_read_byte(&e7[1]) != 0) return 0;
    if (mouse_read_byte(&e7[2]) != 0) return 0;

    // Restaura scaling 1:1
    mouse_send_cmd_ack(0xE6);

    // ALPS tipicamente responde com byte 0 == 0x73 (ou 0x63 / 0x52 em modelos antigos)
    if (e7[0] == 0x73 && (e7[1] == 0x02 || e7[1] == 0x03 || e7[1] == 0x00)) {
        tp_major = e7[1];
        tp_minor = e7[2];
        tp_model = e7[0];
        device_type = MOUSE_TYPE_ALPS_TOUCHPAD;
        klog("MOUSE", "ALPS Laptop TouchPad detectado (Emulacao PS/2)");
        return 1;
    }

    return 0;
}

static void mouse_enqueue_event(const mouse_event_t* ev) {
    int next = (mouse_q_head + 1) % MOUSE_QUEUE_SIZE;
    if (next != mouse_q_tail) {
        mouse_queue[mouse_q_head] = *ev;
        mouse_q_head = next;
    }
}

static void mouse_emit_update(int dx, int dy, int left, int right, int middle, int scroll) {
    int prev_x = cur_mouse_state.x;
    int prev_y = cur_mouse_state.y;
    int prev_l = cur_mouse_state.left_button;
    int prev_r = cur_mouse_state.right_button;
    int prev_m = cur_mouse_state.middle_button;

    cur_mouse_state.x += dx;
    cur_mouse_state.y += dy;

    if (cur_mouse_state.x < mouse_bound_min_x) cur_mouse_state.x = mouse_bound_min_x;
    if (cur_mouse_state.x > mouse_bound_max_x) cur_mouse_state.x = mouse_bound_max_x;
    if (cur_mouse_state.y < mouse_bound_min_y) cur_mouse_state.y = mouse_bound_min_y;
    if (cur_mouse_state.y > mouse_bound_max_y) cur_mouse_state.y = mouse_bound_max_y;

    cur_mouse_state.left_button   = left ? 1 : 0;
    cur_mouse_state.right_button  = right ? 1 : 0;
    cur_mouse_state.middle_button = middle ? 1 : 0;
    cur_mouse_state.scroll_delta  = scroll;

    if (scroll != 0) {
        pending_scroll_delta += scroll;
    }

    int moved = (cur_mouse_state.x != prev_x || cur_mouse_state.y != prev_y);
    int btn_changed = (cur_mouse_state.left_button != prev_l ||
                       cur_mouse_state.right_button != prev_r ||
                       cur_mouse_state.middle_button != prev_m);

    if (moved || btn_changed || scroll != 0) {
        mouse_event_t ev;
        ev.x = cur_mouse_state.x;
        ev.y = cur_mouse_state.y;
        ev.dx = cur_mouse_state.x - prev_x;
        ev.dy = cur_mouse_state.y - prev_y;
        ev.left_button   = cur_mouse_state.left_button;
        ev.right_button  = cur_mouse_state.right_button;
        ev.middle_button = cur_mouse_state.middle_button;
        ev.scroll_delta  = scroll;
        ev.moved = moved;
        ev.buttons_changed = btn_changed;
        mouse_enqueue_event(&ev);
    }
}

static void process_synaptics_packet(void) {
    // Verifica bits de sincronizacao do pacote Synaptics 6-bytes
    if ((mouse_packet[0] & 0xC8) != 0x80 || (mouse_packet[3] & 0xC8) != 0xC0) {
        return;
    }

    int abs_x = ((mouse_packet[3] & 0x10) << 8) | ((mouse_packet[1] & 0x0F) << 8) | mouse_packet[4];
    int abs_y = ((mouse_packet[3] & 0x20) << 7) | ((mouse_packet[1] & 0xF0) << 4) | mouse_packet[5];
    int z = (int)mouse_packet[2];

    int phys_left  = (mouse_packet[0] & 0x01) ? 1 : 0;
    int phys_right = (mouse_packet[0] & 0x02) ? 1 : 0;
    int phys_mid   = 0;

    uint32_t now = timer_get_ticks();
    int dx = 0;
    int dy = 0;
    int scroll = 0;

    if (z >= SYN_PRESSURE_TOUCH) {
        if (!syn_finger_down) {
            // Inicio de um novo toque no TouchPad
            syn_finger_down = 1;
            syn_last_x = abs_x;
            syn_last_y = abs_y;
            syn_touch_start_x = abs_x;
            syn_touch_start_y = abs_y;
            syn_touch_start_tick = now;
            syn_max_move_dist = 0;
            syn_edge_scrolling = (abs_x >= SYN_EDGE_SCROLL_X) ? 1 : 0;
            syn_edge_scroll_accum = 0;
        } else {
            int raw_dx = abs_x - syn_last_x;
            int raw_dy = abs_y - syn_last_y;
            syn_last_x = abs_x;
            syn_last_y = abs_y;

            // Filtra saltos espurios de multi-toque
            if (abs_i(raw_dx) < 800 && abs_i(raw_dy) < 800) {
                int dist_from_start = abs_i(abs_x - syn_touch_start_x) + abs_i(abs_y - syn_touch_start_y);
                if (dist_from_start > syn_max_move_dist) {
                    syn_max_move_dist = dist_from_start;
                }

                if (syn_edge_scrolling) {
                    // Rolagem vertical na borda direita do TouchPad
                    syn_edge_scroll_accum += raw_dy;
                    if (syn_edge_scroll_accum >= 120) {
                        scroll = 1; // Rola para cima
                        syn_edge_scroll_accum = 0;
                    } else if (syn_edge_scroll_accum <= -120) {
                        scroll = -1; // Rola para baixo
                        syn_edge_scroll_accum = 0;
                    }
                } else {
                    // Converte coordenadas absolutas do TouchPad em movimento relativo suave
                    // Sensibilidade 1..5 -> divisor 14..6
                    int div = 16 - (mouse_sensitivity * 2);
                    if (div < 4) div = 4;
                    dx = raw_dx / div;
                    dy = -(raw_dy / div); // No Synaptics, Y cresce para cima
                }
            }
        }
    } else if (z < SYN_PRESSURE_RELEASE && syn_finger_down) {
        // Dedo levantado: verifica se foi um Tap-to-Click
        uint32_t duration = now - syn_touch_start_tick;
        if (tap_to_click_enabled && !syn_edge_scrolling &&
            duration <= SYN_TAP_MAX_TICKS && syn_max_move_dist <= SYN_TAP_MAX_DIST) {
            // Sintetiza clique esquerdo curto
            syn_tap_release_tick = now + SYN_TAP_PULSE_TICKS;
            mouse_emit_update(0, 0, 1, phys_right, phys_mid, 0);
        }
        syn_finger_down = 0;
        syn_edge_scrolling = 0;
        syn_edge_scroll_accum = 0;
    }

    int eff_left = phys_left;
    if (syn_tap_release_tick != 0) {
        if (now < syn_tap_release_tick) {
            eff_left = 1;
        } else {
            syn_tap_release_tick = 0;
        }
    }

    mouse_emit_update(dx, dy, eff_left, phys_right, phys_mid, scroll);
}

static void process_ps2_packet(void) {
    unsigned char flags = mouse_packet[0];

    // Se houver overflow em X ou Y, descarta o pacote
    if ((flags & 0x40) || (flags & 0x80)) {
        return;
    }

    int rel_x = (int)mouse_packet[1];
    int rel_y = (int)mouse_packet[2];

    if (flags & 0x10) rel_x -= 256;
    if (flags & 0x20) rel_y -= 256;

    // Aplica escala de sensibilidade (padrao 3 = 1.0x)
    if (mouse_sensitivity != 3) {
        rel_x = (rel_x * mouse_sensitivity) / 3;
        rel_y = (rel_y * mouse_sensitivity) / 3;
    }

    int left   = (flags & 0x01) ? 1 : 0;
    int right  = (flags & 0x02) ? 1 : 0;
    int middle = (flags & 0x04) ? 1 : 0;

    int scroll = 0;
    if (has_wheel) {
        signed char z = (signed char)mouse_packet[3];
        // Na maioria dos mouses PS/2 IntelliMouse: +1 = para baixo ou para cima (4 bits com sinal)
        if (z > 0) scroll = 1;
        else if (z < 0) scroll = -1;
    }

    mouse_emit_update(rel_x, -rel_y, left, right, middle, scroll);
}

void mouse_init(void) {
    int w = (int)fb_get_width();
    int h = (int)fb_get_height();
    cur_mouse_state.x = w / 2;
    cur_mouse_state.y = h / 2;
    cur_mouse_state.left_button = 0;
    cur_mouse_state.right_button = 0;
    cur_mouse_state.middle_button = 0;
    cur_mouse_state.scroll_delta = 0;

    mouse_bound_min_x = 0;
    mouse_bound_min_y = 0;
    mouse_bound_max_x = w - 1;
    mouse_bound_max_y = h - 1;

    mouse_cycle = 0;
    has_wheel = 0;
    use_synaptics_abs = 0;
    device_type = MOUSE_TYPE_PS2_STANDARD;
    mouse_q_head = 0;
    mouse_q_tail = 0;
    pending_scroll_delta = 0;
    syn_finger_down = 0;
    syn_tap_release_tick = 0;

    // 1. Habilita o segundo canal PS/2 (porta auxiliar do mouse/touchpad)
    mouse_wait_write();
    outb(0x64, 0xA8);

    // 2. Le o byte de configuracao do controlador 8042
    mouse_wait_write();
    outb(0x64, 0x20);
    unsigned char status = 0;
    mouse_read_byte(&status);

    // Ativa interrupcoes do teclado (bit 0) e mouse/touchpad (bit 1) + clocks (limpa bits 4 e 5)
    status |= 0x03;
    status &= ~0x30;

    mouse_wait_write();
    outb(0x64, 0x60);
    mouse_wait_write();
    outb(0x60, status);

    // Limpa bytes pendentes antes do probing
    while (inb(0x64) & 0x01) {
        inb(0x60);
    }

    // 3. Reseta configuracoes para o padrao (Set Defaults)
    mouse_send_cmd_ack(0xF6);

    // 4. Tenta detectar TouchPad de Notebook (Synaptics primeiro, depois ALPS)
    int is_synaptics = probe_synaptics_touchpad();
    if (!is_synaptics) {
        int is_alps = probe_alps_touchpad();

        // 5. Sequencia magica para detectar Scroll Wheel (IntelliMouse) em modo PS/2 relativo
        mouse_send_cmd_ack(0xF3); mouse_send_cmd_ack(200);
        mouse_send_cmd_ack(0xF3); mouse_send_cmd_ack(100);
        mouse_send_cmd_ack(0xF3); mouse_send_cmd_ack(80);
        if (mouse_send_cmd_ack(0xF2) == 0) {
            unsigned char mouse_id = 0;
            if (mouse_read_byte(&mouse_id) == 0 && (mouse_id == 3 || mouse_id == 4)) {
                has_wheel = 1;
                if (!is_alps) {
                    device_type = MOUSE_TYPE_PS2_INTELLIMOUSE;
                }
            }
        }
        if (!is_alps) {
            klog("MOUSE", has_wheel ? "Mouse PS/2 IntelliMouse (com Scroll) detectado"
                                    : "Mouse PS/2 Padrao detectado");
        }
    }

    // 6. Habilita envio continuo de pacotes (Enable Data Reporting)
    mouse_send_cmd_ack(0xF4);

    // Limpa quaisquer bytes residuais no buffer do controlador 8042
    while (inb(0x64) & 0x01) {
        inb(0x60);
    }

    // 7. Registra a ISR na IDT (Vetor 44 / IRQ 12) e desmascara IRQ2 + IRQ12
    idt_set_gate(44, (unsigned int)mouse_isr_wrapper);
    pic_unmask_irq(2);
    pic_unmask_irq(12);
}

int mouse_has_wheel(void) {
    return has_wheel;
}

mouse_device_type_t mouse_get_device_type(void) {
    return device_type;
}

const char* mouse_get_device_name(void) {
    switch (device_type) {
        case MOUSE_TYPE_SYNAPTICS_TOUCHPAD:
            return use_synaptics_abs ? "Synaptics Laptop TouchPad (Absoluto + Tap)"
                                     : "Synaptics Laptop TouchPad (PS/2)";
        case MOUSE_TYPE_ALPS_TOUCHPAD:
            return "ALPS Laptop TouchPad (PS/2)";
        case MOUSE_TYPE_PS2_INTELLIMOUSE:
            return "Mouse PS/2 IntelliMouse (Scroll)";
        case MOUSE_TYPE_PS2_STANDARD:
            return "Mouse PS/2 Padrao";
        default:
            return "Nenhum dispositivo apontador";
    }
}

int mouse_is_touchpad(void) {
    return (device_type == MOUSE_TYPE_SYNAPTICS_TOUCHPAD ||
            device_type == MOUSE_TYPE_ALPS_TOUCHPAD);
}

void mouse_set_tap_to_click(int enabled) {
    tap_to_click_enabled = enabled ? 1 : 0;
}

int mouse_get_tap_to_click(void) {
    return tap_to_click_enabled;
}

void mouse_set_sensitivity(int sens) {
    if (sens < 1) sens = 1;
    if (sens > 5) sens = 5;
    mouse_sensitivity = sens;
}

int mouse_get_sensitivity(void) {
    return mouse_sensitivity;
}

void mouse_get_touchpad_info(uint8_t* major, uint8_t* minor, uint8_t* model, uint32_t* caps) {
    if (major) *major = tp_major;
    if (minor) *minor = tp_minor;
    if (model) *model = tp_model;
    if (caps)  *caps  = tp_caps;
}

void mouse_set_bounds(int min_x, int min_y, int max_x, int max_y) {
    uint32_t flags = irq_save();
    mouse_bound_min_x = min_x;
    mouse_bound_min_y = min_y;
    mouse_bound_max_x = max_x;
    mouse_bound_max_y = max_y;
    if (cur_mouse_state.x < min_x) cur_mouse_state.x = min_x;
    if (cur_mouse_state.x > max_x) cur_mouse_state.x = max_x;
    if (cur_mouse_state.y < min_y) cur_mouse_state.y = min_y;
    if (cur_mouse_state.y > max_y) cur_mouse_state.y = max_y;
    irq_restore(flags);
}

void mouse_set_position(int x, int y) {
    uint32_t flags = irq_save();
    cur_mouse_state.x = x;
    cur_mouse_state.y = y;
    if (cur_mouse_state.x < mouse_bound_min_x) cur_mouse_state.x = mouse_bound_min_x;
    if (cur_mouse_state.x > mouse_bound_max_x) cur_mouse_state.x = mouse_bound_max_x;
    if (cur_mouse_state.y < mouse_bound_min_y) cur_mouse_state.y = mouse_bound_min_y;
    if (cur_mouse_state.y > mouse_bound_max_y) cur_mouse_state.y = mouse_bound_max_y;
    irq_restore(flags);
}

void mouse_get_state(mouse_state_t* state) {
    if (!state) return;
    uint32_t flags = irq_save();
    // Auto-libera pulso de tap-to-click mesmo se nao chegar outro pacote
    if (syn_tap_release_tick != 0 && timer_get_ticks() >= syn_tap_release_tick) {
        syn_tap_release_tick = 0;
        cur_mouse_state.left_button = 0;
    }
    *state = cur_mouse_state;
    irq_restore(flags);
}

mouse_state_t mouse_get_state_val(void) {
    mouse_state_t st;
    mouse_get_state(&st);
    return st;
}

int mouse_poll_event(mouse_event_t* event) {
    if (!event) return 0;

    uint32_t flags = irq_save();
    if (mouse_q_head == mouse_q_tail) {
        // Verifica se o pulso do tap-to-click expirou para emitir o release
        if (syn_tap_release_tick != 0 && timer_get_ticks() >= syn_tap_release_tick) {
            syn_tap_release_tick = 0;
            if (cur_mouse_state.left_button) {
                cur_mouse_state.left_button = 0;
                event->x = cur_mouse_state.x;
                event->y = cur_mouse_state.y;
                event->dx = 0;
                event->dy = 0;
                event->left_button = 0;
                event->right_button = cur_mouse_state.right_button;
                event->middle_button = cur_mouse_state.middle_button;
                event->scroll_delta = 0;
                event->moved = 0;
                event->buttons_changed = 1;
                irq_restore(flags);
                return 1;
            }
        }
        irq_restore(flags);
        return 0;
    }

    *event = mouse_queue[mouse_q_tail];
    mouse_q_tail = (mouse_q_tail + 1) % MOUSE_QUEUE_SIZE;
    irq_restore(flags);
    return 1;
}

int mouse_consume_scroll(void) {
    uint32_t flags = irq_save();
    int val = pending_scroll_delta;
    pending_scroll_delta = 0;
    cur_mouse_state.scroll_delta = 0;
    irq_restore(flags);
    return val;
}

void mouse_flush_events(void) {
    uint32_t flags = irq_save();
    mouse_q_head = 0;
    mouse_q_tail = 0;
    pending_scroll_delta = 0;
    irq_restore(flags);
}

void mouse_handler_c(void) {
    unsigned char status = inb(0x64);

    while (status & 0x01) {
        if (!(status & 0x20)) {
            // Byte pertence ao teclado (IRQ1), nao consumir aqui!
            break;
        }

        unsigned char b = inb(0x60);

        if (use_synaptics_abs) {
            // Pacote Synaptics Absoluto: 6 bytes
            if (mouse_cycle == 0) {
                if ((b & 0xC8) == 0x80) {
                    mouse_packet[0] = b;
                    mouse_cycle = 1;
                }
            } else if (mouse_cycle == 3) {
                if ((b & 0xC8) == 0xC0) {
                    mouse_packet[3] = b;
                    mouse_cycle = 4;
                } else {
                    mouse_cycle = 0; // Ressincroniza
                }
            } else {
                mouse_packet[mouse_cycle++] = b;
                if (mouse_cycle >= 6) {
                    mouse_cycle = 0;
                    process_synaptics_packet();
                }
            }
        } else {
            // Pacote PS/2 Padrao (3 bytes) ou IntelliMouse (4 bytes)
            if (mouse_cycle == 0) {
                if (b & 0x08) {
                    mouse_packet[0] = b;
                    mouse_cycle = 1;
                }
            } else if (mouse_cycle == 1) {
                mouse_packet[1] = b;
                mouse_cycle = 2;
            } else if (mouse_cycle == 2) {
                mouse_packet[2] = b;
                if (has_wheel) {
                    mouse_cycle = 3;
                } else {
                    mouse_cycle = 0;
                    process_ps2_packet();
                }
            } else if (mouse_cycle == 3) {
                mouse_packet[3] = b;
                mouse_cycle = 0;
                process_ps2_packet();
            }
        }

        status = inb(0x64);
    }

    pic_send_eoi(12);
}
