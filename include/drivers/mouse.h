#ifndef DRIVERS_MOUSE_H
#define DRIVERS_MOUSE_H

#include <libc/stdint.h>

typedef enum {
    MOUSE_TYPE_NONE = 0,
    MOUSE_TYPE_PS2_STANDARD,
    MOUSE_TYPE_PS2_INTELLIMOUSE,
    MOUSE_TYPE_SYNAPTICS_TOUCHPAD,
    MOUSE_TYPE_ALPS_TOUCHPAD
} mouse_device_type_t;

typedef struct {
    int x;
    int y;
    int left_button;
    int right_button;
    int middle_button;
    int scroll_delta;
} mouse_state_t;

typedef struct {
    int x;
    int y;
    int dx;
    int dy;
    int left_button;
    int right_button;
    int middle_button;
    int scroll_delta;
    int moved;
    int buttons_changed;
} mouse_event_t;

void mouse_init(void);
int  mouse_has_wheel(void);
void mouse_get_state(mouse_state_t* state);
mouse_state_t mouse_get_state_val(void);
void mouse_set_position(int x, int y);
void mouse_set_bounds(int min_x, int min_y, int max_x, int max_y);
void mouse_handler_c(void);

// Fila de eventos pura (desacoplada de VGA/Shell/GUI)
int  mouse_poll_event(mouse_event_t* event);
int  mouse_consume_scroll(void);
void mouse_flush_events(void);

// Deteccao e configuracao de TouchPad de Notebook (Synaptics / ALPS / PS2)
mouse_device_type_t mouse_get_device_type(void);
const char* mouse_get_device_name(void);
int  mouse_is_touchpad(void);
void mouse_set_tap_to_click(int enabled);
int  mouse_get_tap_to_click(void);
void mouse_set_sensitivity(int sens); // 1 (lento) .. 5 (rapido), padrao 3
int  mouse_get_sensitivity(void);
void mouse_get_touchpad_info(uint8_t* major, uint8_t* minor, uint8_t* model, uint32_t* caps);

#endif // DRIVERS_MOUSE_H
