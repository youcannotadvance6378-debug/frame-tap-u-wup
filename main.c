/*
 * Frame Tap U WUP
 * Standalone Switch Frame Tap receiver for the WUP-010 GamePad.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Milestone 0.3.1:
 * - TCP port 9950 and the "SFTR" v2 protocol (what Switch Frame Tap really sends);
 * - game audio on the GamePad speakers / headphones;
 * - GamePad buttons and sticks forwarded to the Switch ("SFTI").
 *
 * Video is received and thrown away: the GamePad's decoder cannot play it.
 */
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "wup.h"

WUP_APP("Frame Tap U WUP");

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define SWITCH_PORT      9950
#define SFT_HEADER_SIZE  32
#define SFT_F_VIDEO      2
#define SFT_F_AUDIO      8
#define SFT_F_STATUS     16
#define SFT_F_INPUT      128               /* the Switch accepts a controller */
#define SFT_MAX_PAYLOAD  (16u * 1024 * 1024)   /* more than this: out of sync */

#define AUDIO_MAX_QUEUED 7200              /* 150 ms at 48 kHz */
#define AUDIO_CUSHION    2400              /* 50 ms of silence ahead after running dry */
#define SILENCE_MS       6000              /* the Switch sends at least one header a second */
#define INPUT_HOLD_MS    3000
#define PAD_REPEAT_MS    100               /* the Switch lets go after 500 ms of silence */
#define STICK_DEADZONE   (WUP_STICK_MAX / 10)

#define KEY_W 92
#define KEY_H 54
#define KEY_GAP 14
#define KEY_X 215
#define KEY_Y 160

static int net_ok;
static int stream_fd = -1;
static char ip_digits[12];
static int ip_count;
static char status_text[96] = "Enter the Switch IP address";
static int touch_was_down;

typedef struct {
    u8 header[SFT_HEADER_SIZE];
    unsigned header_have;
    u32 payload_left;
    int is_audio;
    u8 carry[4];                 /* an audio frame (L,R) split between two reads */
    unsigned carry_have;
    u32 packets, video_packets, audio_packets;
    u32 width, height;
    u32 input_seen_ms;
    int input_seen;
} stream_state_t;

static stream_state_t stream_state;
static int audio_ok;
static u32 last_data_ms;

static u8 pad_out[32];           /* the message being sent */
static unsigned pad_left;
static u8 pad_last[32];
static u32 pad_last_ms;

static u32 now_ms(void) {
    /* wup_us() wraps after ~71 minutes: count the time ourselves */
    static u32 last_us, ms, rest;
    u32 us = wup_us();
    rest += us - last_us;
    last_us = us;
    ms += rest / 1000u;
    rest %= 1000u;
    return ms;
}

static u16 le16(const u8 *p) { return (u16)(p[0] | (p[1] << 8)); }
static u32 le32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static void put32(u8 *p, u32 v) {
    p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}

static void set_status(const char *s) {
    size_t n = strlen(s);
    if (n >= sizeof status_text) n = sizeof status_text - 1;
    memcpy(status_text, s, n);
    status_text[n] = 0;
}

static void draw_button(int x, int y, const char *label, int width) {
    gfx_rrect(x, y, width, KEY_H, 12, RGB(43, 61, 91), 256);
    gfx_text_c(&font_body, x + width / 2, y + 36, label, RGB(255, 255, 255));
}

static void draw_ip_entry(void) {
    wup_screen();
    gfx_vgrad24(0, 0, GFX_W, GFX_H, C24(18, 38, 78), C24(5, 9, 22));

    gfx_text_c(&font_big, GFX_W / 2, 55, "FRAME TAP U", RGB(255, 255, 255));
    gfx_text_c(&font_body, GFX_W / 2, 94, "CONNECT TO NINTENDO SWITCH", RGB(110, 195, 255));

    char display[16];
    int out = 0;
    for (int i = 0; i < 12; i++) {
        display[out++] = i < ip_count ? ip_digits[i] : '_';
        if (i == 2 || i == 5 || i == 8) display[out++] = '.';
    }
    display[out] = 0;

    gfx_rrect(205, 112, 445, 42, 10, RGB(14, 25, 46), 256);
    gfx_text_c(&font_body, GFX_W / 2, 141, display, RGB(255, 255, 255));

    draw_button(KEY_X, KEY_Y, "1", KEY_W);
    draw_button(KEY_X + KEY_W + KEY_GAP, KEY_Y, "2", KEY_W);
    draw_button(KEY_X + 2 * (KEY_W + KEY_GAP), KEY_Y, "3", KEY_W);

    draw_button(KEY_X, KEY_Y + KEY_H + KEY_GAP, "4", KEY_W);
    draw_button(KEY_X + KEY_W + KEY_GAP, KEY_Y + KEY_H + KEY_GAP, "5", KEY_W);
    draw_button(KEY_X + 2 * (KEY_W + KEY_GAP), KEY_Y + KEY_H + KEY_GAP, "6", KEY_W);

    draw_button(KEY_X, KEY_Y + 2 * (KEY_H + KEY_GAP), "7", KEY_W);
    draw_button(KEY_X + KEY_W + KEY_GAP, KEY_Y + 2 * (KEY_H + KEY_GAP), "8", KEY_W);
    draw_button(KEY_X + 2 * (KEY_W + KEY_GAP), KEY_Y + 2 * (KEY_H + KEY_GAP), "9", KEY_W);

    draw_button(KEY_X, KEY_Y + 3 * (KEY_H + KEY_GAP), "CLEAR", KEY_W);
    draw_button(KEY_X + KEY_W + KEY_GAP, KEY_Y + 3 * (KEY_H + KEY_GAP), "0", KEY_W);
    draw_button(KEY_X + 2 * (KEY_W + KEY_GAP), KEY_Y + 3 * (KEY_H + KEY_GAP), "DELETE", KEY_W);

    gfx_rrect(575, 255, 170, 70, 14, RGB(25, 126, 83), 256);
    gfx_text_c(&font_body, 660, 298, "CONNECT", RGB(255, 255, 255));

    gfx_text_c(&font_body, GFX_W / 2, 447,
               status_text, RGB(220, 225, 238));
    gfx_text_c(&font_body, GFX_W / 2, 474,
               "Enter 12 digits: 192168001025 = 192.168.1.25",
               RGB(150, 175, 210));
    gfx_present_all();
}

static int hit(int x, int y, int bx, int by, int bw, int bh) {
    return x >= bx && x < bx + bw && y >= by && y < by + bh;
}

static int parse_ip(struct in_addr *out) {
    if (ip_count != 12) return -1;
    u32 octet[4] = { 0, 0, 0, 0 };
    for (int part = 0; part < 4; part++) {
        for (int j = 0; j < 3; j++)
            octet[part] = octet[part] * 10u + (u32)(ip_digits[part * 3 + j] - '0');
        if (octet[part] > 255) return -1;
    }
    u32 host = (octet[0] << 24) | (octet[1] << 16) |
               (octet[2] << 8) | octet[3];
    out->s_addr = htonl(host);
    return 0;
}

static void ip_file(char *out, size_t n) {
    snprintf(out, n, "%s/ip.txt", wup_app_dir());
}

static void save_ip(void) {
    char path[128];
    ip_file(path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(ip_digits, 1, sizeof ip_digits, f);
    fclose(f);
}

static void load_ip(void) {
    char path[128], saved[sizeof ip_digits];
    ip_file(path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    if (fread(saved, 1, sizeof saved, f) == sizeof saved) {
        int i = 0;
        while (i < 12 && saved[i] >= '0' && saved[i] <= '9') i++;
        if (i == 12) {
            memcpy(ip_digits, saved, sizeof ip_digits);
            ip_count = 12;
            set_status("Ready. Tap CONNECT.");
        }
    }
    fclose(f);
}

static int connect_switch(void) {
    struct in_addr address;
    if (parse_ip(&address) < 0) {
        set_status("Invalid IP. Check each group (000-255).");
        return -1;
    }

    set_status("Connecting to Switch Frame Tap...");
    draw_ip_entry();

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        set_status("Could not create TCP socket.");
        return -1;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_in target;
    memset(&target, 0, sizeof target);
    target.sin_family = AF_INET;
    target.sin_port = htons(SWITCH_PORT);
    target.sin_addr = address;

    int rc = connect(fd, (const struct sockaddr *)&target, sizeof target);
    if (rc < 0 && errno != EINPROGRESS && errno != EWOULDBLOCK) {
        close(fd);
        set_status("Connection failed. Check the Switch IP and sender.");
        return -1;
    }

    if (rc < 0) {
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        rc = poll(&pfd, 1, 5000);
        if (rc <= 0) {
            close(fd);
            set_status("Connection timed out. Is Switch Frame Tap running?");
            return -1;
        }
        int socket_error = 0;
        socklen_t error_len = sizeof socket_error;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &error_len) < 0 ||
            socket_error != 0) {
            close(fd);
            char message[96];
            snprintf(message, sizeof message,
                     "Refused (error %d). Set Connection to Network, restart Switch.",
                     socket_error);
            set_status(message);
            return -1;
        }
    }

    memset(&stream_state, 0, sizeof stream_state);
    memset(pad_last, 0, sizeof pad_last);
    pad_left = 0;
    stream_fd = fd;
    last_data_ms = now_ms();
    audio_ok = wup_audio_open() == 0;
    /* One keyframe request tells the Switch this viewer can ask for them, so it
       sends big keyframes far less often: less Wi-Fi traffic. */
    send(fd, "SFTK", 4, MSG_DONTWAIT);
    save_ip();
    set_status("Connected.");
    wup_log("Frame Tap U WUP: connected to Switch Frame Tap\n");
    return 0;
}

static void play_audio(stream_state_t *s, const u8 *data, unsigned length) {
    static int16_t samples[1024 * 2];
    while (length) {
        unsigned have = s->carry_have;
        memcpy(samples, s->carry, have);
        unsigned take = sizeof samples - have;
        if (take > length) take = length;
        memcpy((u8 *)samples + have, data, take);
        data += take;
        length -= take;
        have += take;
        s->carry_have = have % 4;
        memcpy(s->carry, (u8 *)samples + have - s->carry_have, s->carry_have);
        /* too far behind: drop, so the sound does not lag more and more */
        if (audio_ok && have >= 4) {
            int queued = wup_audio_queued();
            /* ran dry (a late packet): leave a margin, or every late one clicks */
            if (!queued) {
                static const int16_t silence[AUDIO_CUSHION * 2];
                wup_audio_queue(silence, AUDIO_CUSHION);
            }
            if (queued < AUDIO_MAX_QUEUED)
                wup_audio_queue(samples, (int)(have / 4));
        }
    }
}

static int parse_header(stream_state_t *s) {
    const u8 *h = s->header;
    if (memcmp(h, "SFTR", 4) != 0 || le16(h + 4) != 2) return -1;
    u16 flags = le16(h + 6);
    u32 length = le32(h + 20);
    if (length > SFT_MAX_PAYLOAD) return -1;

    if (flags & SFT_F_INPUT) {
        s->input_seen = 1;
        s->input_seen_ms = now_ms();
    }
    s->is_audio = 0;
    s->carry_have = 0;
    if (!(flags & SFT_F_STATUS)) {
        if (flags & SFT_F_AUDIO) {
            /* in audio packets width = sample rate, height = channels */
            s->is_audio = le32(h + 8) == 48000 && le32(h + 12) == 2;
            s->audio_packets++;
        } else if (flags & SFT_F_VIDEO) {
            s->width = le32(h + 8);
            s->height = le32(h + 12);
            s->video_packets++;
        }
    }
    s->packets++;
    s->payload_left = length;
    if (!length) s->header_have = 0;
    return 0;
}

static int consume_stream_bytes(stream_state_t *s, const u8 *data, unsigned length) {
    while (length) {
        if (s->header_have < SFT_HEADER_SIZE) {
            unsigned need = SFT_HEADER_SIZE - s->header_have;
            unsigned take = length < need ? length : need;
            memcpy(s->header + s->header_have, data, take);
            s->header_have += take;
            data += take;
            length -= take;
            if (s->header_have == SFT_HEADER_SIZE && parse_header(s) < 0) return -1;
            continue;
        }

        unsigned take = length < s->payload_left ? length : s->payload_left;
        if (s->is_audio) play_audio(s, data, take);
        s->payload_left -= take;
        data += take;
        length -= take;
        if (!s->payload_left) s->header_have = 0;
    }
    return 0;
}

/* Reads what has arrived, but only so much at once: the controller must go out too. */
static int poll_stream(void) {
    struct pollfd pfd;
    pfd.fd = stream_fd;
    pfd.events = POLLIN;
    pfd.revents = 0;

    int ready = poll(&pfd, 1, 4);
    if (ready < 0) return -1;
    if (ready) {
        static u8 buffer[8192];
        for (int i = 0; i < 8; i++) {
            int n = (int)recv(stream_fd, buffer, sizeof buffer, MSG_DONTWAIT);
            if (n == 0) return -1;
            if (n < 0) {
                if (errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR) break;
                return -1;
            }
            last_data_ms = now_ms();
            if (consume_stream_bytes(&stream_state, buffer, (unsigned)n) < 0)
                return -1;
        }
        if (pfd.revents & (POLLERR | POLLNVAL)) return -1;
    }
    return now_ms() - last_data_ms > SILENCE_MS ? -1 : 0;
}

static int input_accepted(void) {
    return stream_state.input_seen &&
           now_ms() - stream_state.input_seen_ms < INPUT_HOLD_MS;
}

static int stick_value(int which, int axis) {
    int v = wup_stick(which, axis);
    int a = v < 0 ? -v : v;
    if (a < STICK_DEADZONE) return 0;
    a = (a - STICK_DEADZONE) * 32767 / (WUP_STICK_MAX - STICK_DEADZONE);
    if (a > 32767) a = 32767;
    return v < 0 ? -a : a;
}

static u32 switch_buttons(unsigned held) {
    /* the order is the Switch's HidNpadButton bits; 18 is HOME (the TV button) */
    static const struct { unsigned wup; u8 bit; } map[] = {
        { WUP_A, 0 }, { WUP_B, 1 }, { WUP_X, 2 }, { WUP_Y, 3 },
        { WUP_L3, 4 }, { WUP_R3, 5 }, { WUP_L, 6 }, { WUP_R, 7 },
        { WUP_ZL, 8 }, { WUP_ZR, 9 }, { WUP_PLUS, 10 }, { WUP_MINUS, 11 },
        { WUP_LEFT, 12 }, { WUP_UP, 13 }, { WUP_RIGHT, 14 }, { WUP_DOWN, 15 },
        { WUP_TV, 18 },
    };
    u32 out = 0;
    /* + and - together disconnect: not sent to the game */
    if ((held & (WUP_PLUS | WUP_MINUS)) == (WUP_PLUS | WUP_MINUS))
        held &= ~(unsigned)(WUP_PLUS | WUP_MINUS);
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
        if (held & map[i].wup) out |= 1u << map[i].bit;
    return out;
}

static int send_controller(unsigned held) {
    if (!pad_left) {
        if (!input_accepted()) return 0;
        u8 msg[32];
        memset(msg, 0, sizeof msg);
        memcpy(msg, "SFTI", 4);
        put32(msg + 4, 1);
        put32(msg + 8, switch_buttons(held));
        put32(msg + 16, (u32)stick_value(0, 0));
        put32(msg + 20, (u32)stick_value(0, 1));
        put32(msg + 24, (u32)stick_value(1, 0));
        put32(msg + 28, (u32)stick_value(1, 1));
        if (!memcmp(msg, pad_last, 32) && now_ms() - pad_last_ms < PAD_REPEAT_MS)
            return 0;
        memcpy(pad_out, msg, 32);
        memcpy(pad_last, msg, 32);
        pad_last_ms = now_ms();
        pad_left = 32;
    }
    int n = (int)send(stream_fd, pad_out + 32 - pad_left, pad_left, MSG_DONTWAIT);
    if (n > 0) pad_left -= (unsigned)n;
    else if (n < 0 && errno != EWOULDBLOCK && errno != EAGAIN && errno != EINTR) return -1;
    return 0;
}

static void disconnect(const char *why) {
    close(stream_fd);
    stream_fd = -1;
    if (audio_ok) wup_audio_close();
    audio_ok = 0;
    set_status(why);
}

static u32 screen_state(void) {
    return (stream_state.width << 16) ^ (stream_state.height << 3) ^
           (stream_state.video_packets ? 4u : 0u) ^
           (stream_state.audio_packets ? 2u : 0u) ^ (input_accepted() ? 1u : 0u);
}

static void draw_connected(void) {
    wup_screen();
    gfx_vgrad24(0, 0, GFX_W, GFX_H, C24(9, 45, 65), C24(4, 12, 24));
    gfx_text_c(&font_big, GFX_W / 2, 82, "FRAME TAP U", RGB(255, 255, 255));
    gfx_text_c(&font_body, GFX_W / 2, 124, "SWITCH CONNECTION", RGB(110, 195, 255));

    char line[80];
    if (stream_state.video_packets)
        snprintf(line, sizeof line, "Switch video: %lu x %lu (not shown)",
                 (unsigned long)stream_state.width,
                 (unsigned long)stream_state.height);
    else
        snprintf(line, sizeof line, "Waiting for a game on the Switch...");
    gfx_text_c(&font_body, GFX_W / 2, 200, line, RGB(255, 255, 255));

    gfx_text_c(&font_body, GFX_W / 2, 245,
               stream_state.audio_packets ? "Audio: playing" :
               "Audio: none yet (enable Game audio on the Switch)",
               RGB(200, 220, 240));
    gfx_text_c(&font_body, GFX_W / 2, 290,
               input_accepted() ? "Controller: active" :
               "Controller: off (enable Controls from the viewer)",
               RGB(200, 220, 240));

    gfx_text_c(&font_body, GFX_W / 2, 410,
               "Hold + and - to disconnect  |  HOME to exit",
               RGB(185, 195, 215));
    gfx_text_c(&font_body, GFX_W / 2, 445,
               "TV button = Switch HOME", RGB(185, 195, 215));
    gfx_present_all();
}

int main(void) {
    wup_screen();
    net_ok = wup_net_init() == 0;
    if (!net_ok)
        set_status("Wi-Fi is not ready. Join a network in the Homebrew Menu.");

    load_ip();

    u32 last_draw = 0;
    u32 combo_since = 0;
    u32 shown = 0;
    unsigned held = wup_buttons();

    for (;;) {
        /* while streaming, poll_stream() does the waiting: sleeping 16 ms here
           would limit how fast the stream can be read */
        wup_sleep(stream_fd >= 0 ? 1 : 16);
        u32 now = now_ms();
        unsigned buttons = wup_buttons();
        unsigned pressed = buttons & ~held;
        held = buttons;

        if (pressed & WUP_HOME) break;

        if (stream_fd >= 0) {
            unsigned combo = WUP_PLUS | WUP_MINUS;
            if ((buttons & combo) != combo) combo_since = 0;
            else if (!combo_since) combo_since = now | 1;

            if (combo_since && now - combo_since >= 1000) {
                combo_since = 0;
                disconnect("Disconnected.");
            } else if (poll_stream() < 0 || send_controller(buttons) < 0) {
                disconnect("Stream disconnected. Check the Switch and reconnect.");
            }

            if (stream_fd >= 0) {
                if (now - last_draw >= 500 && screen_state() != shown) {
                    shown = screen_state();
                    draw_connected();
                    last_draw = now;
                }
                continue;
            }
            touch_was_down = 1;
        }

        if (net_ok) {
            int tx, ty;
            int down = wup_touch(&tx, &ty);
            if (down && !touch_was_down) {
                int row_y = KEY_Y;
                int col_x = KEY_X;
                int key = -1;

                for (int row = 0; row < 3; row++) {
                    for (int col = 0; col < 3; col++) {
                        int bx = col_x + col * (KEY_W + KEY_GAP);
                        int by = row_y + row * (KEY_H + KEY_GAP);
                        if (hit(tx, ty, bx, by, KEY_W, KEY_H))
                            key = row * 3 + col + 1;
                    }
                }

                int bottom_y = KEY_Y + 3 * (KEY_H + KEY_GAP);
                if (hit(tx, ty, KEY_X, bottom_y, KEY_W, KEY_H)) {
                    ip_count = 0;
                } else if (hit(tx, ty, KEY_X + KEY_W + KEY_GAP, bottom_y, KEY_W, KEY_H)) {
                    key = 0;
                } else if (hit(tx, ty, KEY_X + 2 * (KEY_W + KEY_GAP), bottom_y, KEY_W, KEY_H)) {
                    if (ip_count > 0) ip_count--;
                } else if (hit(tx, ty, 575, 255, 170, 70)) {
                    if (connect_switch() == 0) {
                        draw_connected();
                        shown = screen_state();
                        last_draw = now;
                    }
                }

                if (key >= 0 && ip_count < 12) {
                    ip_digits[ip_count++] = (char)('0' + key);
                    set_status(ip_count == 12 ? "Ready. Tap CONNECT." :
                                                "Enter 3 digits for each IP group.");
                }
                last_draw = 0;
            }
            touch_was_down = down;
        } else {
            if (pressed & WUP_B) break;
        }

        if (now - last_draw >= 200) {
            draw_ip_entry();
            last_draw = now;
        }
    }

    if (stream_fd >= 0) disconnect("");
    return 0;
}
