#include <games/snake.h>
#include <drivers/fb.h>
#include <drivers/vga.h>
#include <drivers/keyboard.h>
#include <arch/i386/timer.h>
#include <libc/stdlib.h>
#include <libc/string.h>

#define MAX_SNAKE_LEN (VGA_MAX_WIDTH * VGA_MAX_HEIGHT)

#define DIR_UP    0
#define DIR_DOWN  1
#define DIR_LEFT  2
#define DIR_RIGHT 3

#define KEY_SPACE ' '

static int high_score = 0;
static int snake_x[MAX_SNAKE_LEN];
static int snake_y[MAX_SNAKE_LEN];

static unsigned int pseudo_rand_state = 123456789;
static unsigned int snake_rand(void) {
    pseudo_rand_state = pseudo_rand_state * 1103515245U + 12345U;
    return (pseudo_rand_state >> 16) & 0x7FFFU;
}

static inline void draw_char(int x, int y, char c, unsigned char fg, unsigned char bg) {
    vga_set_cell(x, y, c, fg, bg);
}

static void draw_string(int x, int y, const char* str, unsigned char fg, unsigned char bg) {
    for (int i = 0; str[i] != '\0' && (x + i) < VGA_WIDTH; i++) {
        if (x + i >= 0) {
            draw_char(x + i, y, str[i], fg, bg);
        }
    }
}

static void draw_number(int x, int y, int num, unsigned char fg, unsigned char bg) {
    char buf[16];
    itoa(num, buf, 10);
    draw_string(x, y, buf, fg, bg);
}

static void draw_arena_border(int offset_x, int offset_y, int board_w, int board_h) {
    // Borda superior
    draw_char(offset_x - 1, offset_y - 1, '+', VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    for (int x = 0; x < board_w; x++) {
        draw_char(offset_x + x, offset_y - 1, '-', VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    }
    draw_char(offset_x + board_w, offset_y - 1, '+', VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);

    // Bordas laterais
    for (int y = 0; y < board_h; y++) {
        draw_char(offset_x - 1, offset_y + y, '|', VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        draw_char(offset_x + board_w, offset_y + y, '|', VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    }

    // Borda inferior
    draw_char(offset_x - 1, offset_y + board_h, '+', VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    for (int x = 0; x < board_w; x++) {
        draw_char(offset_x + x, offset_y + board_h, '-', VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    }
    draw_char(offset_x + board_w, offset_y + board_h, '+', VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
}

static void spawn_food_pos(int board_w, int board_h, int snake_len, int* out_x, int* out_y) {
    for (int tries = 0; tries < 256; tries++) {
        int fx = (int)(snake_rand() % (unsigned int)board_w);
        int fy = (int)(snake_rand() % (unsigned int)board_h);
        int ok = 1;
        for (int i = 0; i < snake_len; i++) {
            if (snake_x[i] == fx && snake_y[i] == fy) {
                ok = 0;
                break;
            }
        }
        if (ok) {
            *out_x = fx;
            *out_y = fy;
            return;
        }
    }
    // Fallback deterministico sem loop infinito
    for (int fy = 0; fy < board_h; fy++) {
        for (int fx = 0; fx < board_w; fx++) {
            int ok = 1;
            for (int i = 0; i < snake_len; i++) {
                if (snake_x[i] == fx && snake_y[i] == fy) {
                    ok = 0;
                    break;
                }
            }
            if (ok) {
                *out_x = fx;
                *out_y = fy;
                return;
            }
        }
    }
    *out_x = 0;
    *out_y = 0;
}

void snake_game_main(void) {
    vga_set_mouse_visible(0);

    // Em monitores grandes (ex: 27" 1920x1080), usa fonte 2x retro para caracteres classicos grandes e legiveis
    int prev_scale = vga_get_font_scale();
    if (fb_get_width() >= 1600 && prev_scale == 1) {
        vga_set_font_scale(2);
    }

    vga_clear();
    keyboard_flush();

    // Adapta arena em caracteres para preencher toda a tela (deixando cabecalho no topo e rodape embaixo)
    int screen_w = VGA_WIDTH - 1; // exclui coluna da scrollbar do terminal
    int screen_h = VGA_HEIGHT;

    int offset_x = 2;
    int offset_y = 3;
    int board_w  = screen_w - (offset_x * 2);
    int board_h  = screen_h - offset_y - 3;

    if (board_w < 30) { board_w = 30; offset_x = 1; }
    if (board_h < 14) { board_h = 14; offset_y = 2; }
    if (offset_x + board_w >= screen_w) board_w = screen_w - offset_x - 1;
    if (offset_y + board_h >= screen_h - 2) board_h = screen_h - offset_y - 3;

    int max_cells = board_w * board_h;
    if (max_cells > MAX_SNAKE_LEN) max_cells = MAX_SNAKE_LEN;

    int play_again = 1;

    while (play_again) {
        vga_clear();
        keyboard_flush();

        // Inicializa semente pseudo-aleatoria com o timer
        pseudo_rand_state ^= timer_get_ticks();

        // Estado da Cobra (velocidade inicial calma e confortavel: 180ms reais por passo via PIT 100Hz)
        int snake_len = 4;
        int dir = DIR_RIGHT;
        int next_dir = DIR_RIGHT;
        int score = 0;
        int level = 1;
        int delay_ms = 180;
        int paused = 0;
        int game_over = 0;

        // Posicao inicial da cobra
        int start_x = board_w / 4;
        if (start_x < snake_len + 1) start_x = snake_len + 1;
        int start_y = board_h / 2;
        for (int i = 0; i < snake_len; i++) {
            snake_x[i] = start_x - i;
            snake_y[i] = start_y;
        }

        // Posicao inicial da comida
        int food_x = board_w / 2;
        int food_y = board_h / 2;

        // Bonus fruit ($)
        int bonus_x = -1;
        int bonus_y = -1;
        int bonus_timer = 0;

        // Desenha moldura e cabecalho classico adaptado a largura da tela
        draw_arena_border(offset_x, offset_y, board_w, board_h);

        int hdr_score_x = (screen_w >= 90) ? (screen_w / 2 - 18) : 28;
        int hdr_rec_x   = hdr_score_x + 16;
        int hdr_lvl_x   = hdr_rec_x + 19;

        draw_string(2, 0, "=== migOS Snake Game ===", VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        draw_string(hdr_score_x, 0, "Score: ", VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        draw_number(hdr_score_x + 7, 0, score, VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        draw_string(hdr_rec_x, 0, "Recorde: ", VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        draw_number(hdr_rec_x + 9, 0, high_score, VGA_COLOR_LIGHT_MAGENTA, VGA_COLOR_BLACK);
        draw_string(hdr_lvl_x, 0, "Nivel: ", VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        draw_number(hdr_lvl_x + 7, 0, level, VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);

        // Rodape de controles centralizado abaixo da arena
        const char* foot1 = "[WASD / Setas] Mover   [Espaco/P] Pausa   [Q/ESC] Sair";
        const char* foot2 = "migOS Arcade Classics | Pressione Q ou ESC para voltar ao SO";
        int f1_x = (screen_w - (int)strlen(foot1)) / 2;
        int f2_x = (screen_w - (int)strlen(foot2)) / 2;
        if (f1_x < 1) f1_x = 1;
        if (f2_x < 1) f2_x = 1;
        int foot_y = offset_y + board_h + 1;
        if (foot_y < screen_h)     draw_string(f1_x, foot_y, foot1, VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        if (foot_y + 1 < screen_h) draw_string(f2_x, foot_y + 1, foot2, VGA_COLOR_DARK_GREY, VGA_COLOR_BLACK);

        // Desenha cobra e comida iniciais
        for (int i = 1; i < snake_len; i++) {
            draw_char(offset_x + snake_x[i], offset_y + snake_y[i], 'o', VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        }
        draw_char(offset_x + snake_x[0], offset_y + snake_y[0], '@', VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        draw_char(offset_x + food_x, offset_y + food_y, '*', VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);

        while (!game_over) {
            // Temporizacao REAL via PIT 100 Hz (1 tick = 10ms): velocidade lenta, constante e independente da CPU!
            unsigned int delay_ticks = (unsigned int)(delay_ms / 10);
            if (delay_ticks < 6) delay_ticks = 6;
            unsigned int target_tick = timer_get_ticks() + delay_ticks;

            while (paused || (int)(timer_get_ticks() - target_tick) < 0) {
                key_event_t kev;
                while (keyboard_poll_event(&kev)) {
                    if (!kev.pressed) continue;
                    unsigned char key = kev.key;

                    if (key == 'w' || key == 'W' || key == KEY_UP_ARROW) {
                        if (dir != DIR_DOWN) next_dir = DIR_UP;
                    } else if (key == 's' || key == 'S' || key == KEY_DOWN_ARROW) {
                        if (dir != DIR_UP) next_dir = DIR_DOWN;
                    } else if (key == 'a' || key == 'A' || key == KEY_LEFT_ARROW) {
                        if (dir != DIR_RIGHT) next_dir = DIR_LEFT;
                    } else if (key == 'd' || key == 'D' || key == KEY_RIGHT_ARROW) {
                        if (dir != DIR_LEFT) next_dir = DIR_RIGHT;
                    } else if (key == KEY_SPACE || key == 'p' || key == 'P') {
                        paused = !paused;
                        int px = offset_x + (board_w - 18) / 2;
                        int py = offset_y + board_h / 2;
                        if (paused) {
                            draw_string(px, py, " [ JOGO PAUSADO ] ", VGA_COLOR_YELLOW, VGA_COLOR_BLUE);
                        } else {
                            draw_string(px, py, "                  ", VGA_COLOR_BLACK, VGA_COLOR_BLACK);
                            target_tick = timer_get_ticks() + delay_ticks;
                        }
                    } else if (key == 'q' || key == 'Q' || key == KEY_ESCAPE) {
                        game_over = 1;
                        play_again = 0;
                        break;
                    }
                }

                if (game_over) break;
                __asm__ volatile ("hlt");
            }

            if (game_over) break;

            dir = next_dir;

            // Calcula nova cabeca
            int new_head_x = snake_x[0];
            int new_head_y = snake_y[0];

            if (dir == DIR_UP)         new_head_y--;
            else if (dir == DIR_DOWN)  new_head_y++;
            else if (dir == DIR_LEFT)  new_head_x--;
            else if (dir == DIR_RIGHT) new_head_x++;

            // Checagem de colisao com paredes
            if (new_head_x < 0 || new_head_x >= board_w ||
                new_head_y < 0 || new_head_y >= board_h) {
                game_over = 1;
                break;
            }

            // Verifica se comeu comida ou bonus
            int ate_food = (new_head_x == food_x && new_head_y == food_y);
            int ate_bonus = (bonus_x >= 0 && new_head_x == bonus_x && new_head_y == bonus_y);

            // Checagem de colisao com o proprio corpo
            int body_check = ate_food ? snake_len : (snake_len - 1);
            for (int i = 0; i < body_check; i++) {
                if (snake_x[i] == new_head_x && snake_y[i] == new_head_y) {
                    game_over = 1;
                    break;
                }
            }
            if (game_over) break;

            if (ate_food) {
                score += 10;
                if (snake_len < max_cells - 1) {
                    snake_len++;
                }

                // Aumenta velocidade de forma suave a cada 50 pontos (comeca em 180ms, minimo 90ms)
                level = 1 + (score / 50);
                delay_ms = 180 - ((level - 1) * 12);
                if (delay_ms < 90) delay_ms = 90;

                // Gera nova comida em local livre
                spawn_food_pos(board_w, board_h, snake_len, &food_x, &food_y);

                // Chance de gerar bonus ($)
                if (bonus_x < 0 && (snake_rand() % 4U == 0)) {
                    spawn_food_pos(board_w, board_h, snake_len, &bonus_x, &bonus_y);
                    bonus_timer = 70;
                }
            }

            if (ate_bonus) {
                score += 50;
                bonus_x = -1;
                bonus_y = -1;
                bonus_timer = 0;
            }

            // Limpa o rabo anterior da tela se nao cresceu
            if (!ate_food) {
                int tail_x = snake_x[snake_len - 1];
                int tail_y = snake_y[snake_len - 1];
                draw_char(offset_x + tail_x, offset_y + tail_y, ' ', VGA_COLOR_BLACK, VGA_COLOR_BLACK);
            }

            // Move os segmentos do corpo
            for (int i = snake_len - 1; i > 0; i--) {
                snake_x[i] = snake_x[i - 1];
                snake_y[i] = snake_y[i - 1];
            }
            snake_x[0] = new_head_x;
            snake_y[0] = new_head_y;

            // Desenha o corpo da cobra
            for (int i = 1; i < snake_len; i++) {
                draw_char(offset_x + snake_x[i], offset_y + snake_y[i], 'o', VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            }

            // Desenha a cabeca da cobra
            draw_char(offset_x + snake_x[0], offset_y + snake_y[0], '@', VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);

            // Desenha a comida
            draw_char(offset_x + food_x, offset_y + food_y, '*', VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);

            // Atualiza e desenha bonus
            if (bonus_x >= 0) {
                bonus_timer--;
                if (bonus_timer <= 0) {
                    draw_char(offset_x + bonus_x, offset_y + bonus_y, ' ', VGA_COLOR_BLACK, VGA_COLOR_BLACK);
                    bonus_x = -1;
                    bonus_y = -1;
                } else {
                    draw_char(offset_x + bonus_x, offset_y + bonus_y, '$', VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
                }
            }

            // Atualiza placar no cabecalho
            draw_string(hdr_score_x + 7, 0, "      ", VGA_COLOR_BLACK, VGA_COLOR_BLACK);
            draw_number(hdr_score_x + 7, 0, score, VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            if (score > high_score) {
                high_score = score;
                draw_string(hdr_rec_x + 9, 0, "      ", VGA_COLOR_BLACK, VGA_COLOR_BLACK);
                draw_number(hdr_rec_x + 9, 0, high_score, VGA_COLOR_LIGHT_MAGENTA, VGA_COLOR_BLACK);
            }
            draw_number(hdr_lvl_x + 7, 0, level, VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        }

        if (play_again) {
            // Limpa teclas antigas antes de exibir a caixa classica de Game Over
            keyboard_flush();

            int box_w = 46;
            int box_h = 9;
            int box_x = offset_x + (board_w - box_w) / 2;
            int box_y = offset_y + (board_h - box_h) / 2;
            if (box_x < offset_x) box_x = offset_x;
            if (box_y < offset_y) box_y = offset_y;

            for (int y = 0; y < box_h; y++) {
                for (int x = 0; x < box_w; x++) {
                    draw_char(box_x + x, box_y + y, ' ', VGA_COLOR_WHITE, VGA_COLOR_BLUE);
                }
            }

            draw_string(box_x + 14, box_y + 1, "*** GAME OVER ***", VGA_COLOR_LIGHT_RED, VGA_COLOR_BLUE);
            draw_string(box_x + 11, box_y + 3, "Pontuacao Final: ", VGA_COLOR_WHITE, VGA_COLOR_BLUE);
            draw_number(box_x + 28, box_y + 3, score, VGA_COLOR_YELLOW, VGA_COLOR_BLUE);

            draw_string(box_x + 11, box_y + 4, "Recorde Atual:   ", VGA_COLOR_WHITE, VGA_COLOR_BLUE);
            draw_number(box_x + 28, box_y + 4, high_score, VGA_COLOR_LIGHT_MAGENTA, VGA_COLOR_BLUE);

            draw_string(box_x + 3,  box_y + 6, "[R/Enter] Jogar Novamente | [Q/ESC] Sair", VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLUE);

            // Aguarda decisao drenando TODOS os eventos da fila (nunca trava na derrota!)
            int waiting = 1;
            while (waiting) {
                key_event_t kev;
                while (keyboard_poll_event(&kev)) {
                    if (!kev.pressed) continue;
                    unsigned char key = kev.key;
                    if (key == 'r' || key == 'R' || key == KEY_ENTER || key == '\n' || key == KEY_SPACE) {
                        play_again = 1;
                        waiting = 0;
                        break;
                    } else if (key == 'q' || key == 'Q' || key == KEY_ESCAPE) {
                        play_again = 0;
                        waiting = 0;
                        break;
                    }
                }
                if (waiting) __asm__ volatile ("hlt");
            }
        }
    }

    keyboard_flush();
    if (vga_get_font_scale() != prev_scale) {
        vga_set_font_scale(prev_scale);
    }
    vga_clear();
}
