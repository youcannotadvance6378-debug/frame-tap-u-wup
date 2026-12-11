/*
 * Frame Tap U WUP
 * Standalone Switch Frame Tap receiver for the WUP-010 GamePad.
 *
 * Milestone 0.2.2:
 * - manual Switch IPv4 entry on the GamePad touchscreen;
 * - TCP connection to Switch Frame Tap on port 9950;
 * - parsing of the SWV1 packet header and stream HELLO metadata.
 *
 * Video decoding, audio playback, and controller forwarding are not implemented yet.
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

#define SWITCH_PORT 9899
#define SW_MAGIC 0x31565753u /* "SWV1" */
#define SW_HEADER_SIZE 20
#define SW_HELLO 1
#define SW_VIDEO 2
#define SW_AUDIO 3
#define SW_MAX_PAYLOAD 0x60000u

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
    u8 header[SW_HEADER_SIZE];
    unsigned header_have;
    u32 payload_left;
    u32 payload_size;
    u32 payload_seen;
    u8 packet_type;
    u8 packet_flags;
    u8 hello[24];
    int hello_seen;
    u32 width, height, fps_num, fps_den, audio_rate, audio_channels;
} stream_state_t;

static stream_state_t stream_state;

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

    gfx_text_c(&font_body, GFX_W / 2, 425,
               status_text, RGB(220, 225, 238));
    gfx_text_c(&font_body, GFX_W / 2, 462,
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
        rc = poll(&pfd, 1, 1800);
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
            set_status("Switch refused the connection on TCP port 9899.");
            return -1;
        }
    }

    memset(&stream_state, 0, sizeof stream_state);
    stream_fd = fd;
    set_status("TCP connected. Waiting for stream metadata...");
    wup_log("Frame Tap U WUP: TCP connection to Switch Frame Tap opened\n");
    return 0;
}

static void finish_packet(stream_state_t *s) {
    if (s->packet_type == SW_HELLO && s->payload_size >= sizeof s->hello) {
        memcpy(&s->width, s->hello + 0, 4);
        memcpy(&s->height, s->hello + 4, 4);
        memcpy(&s->fps_num, s->hello + 8, 4);
        memcpy(&s->fps_den, s->hello + 12, 4);
        memcpy(&s->audio_rate, s->hello + 16, 4);
        memcpy(&s->audio_channels, s->hello + 20, 4);
        s->hello_seen = 1;
        set_status("Switch stream detected. Video/audio decoding is next.");
        wup_log("Frame Tap U WUP: SWV1 stream metadata received\n");
    }
    s->header_have = 0;
    s->payload_left = 0;
    s->payload_size = 0;
    s->payload_seen = 0;
}

static int consume_stream_bytes(stream_state_t *s, const u8 *data, unsigned length) {
    while (length) {
        if (s->header_have < SW_HEADER_SIZE) {
            unsigned need = SW_HEADER_SIZE - s->header_have;
            unsigned take = length < need ? length : need;
            memcpy(s->header + s->header_have, data, take);
            s->header_have += take;
            data += take;
            length -= take;
            if (s->header_have < SW_HEADER_SIZE) continue;

            u32 magic;
            memcpy(&magic, s->header, 4);
            if (magic != SW_MAGIC) return -1;

            s->packet_type = s->header[4];
            s->packet_flags = s->header[5];
            memcpy(&s->payload_size, s->header + 8, 4);
            if (s->payload_size > SW_MAX_PAYLOAD) return -1;
            s->payload_left = s->payload_size;
            s->payload_seen = 0;
            memset(s->hello, 0, sizeof s->hello);
            if (!s->payload_left) finish_packet(s);
            continue;
        }

        unsigned take = length < s->payload_left ? length : s->payload_left;
        if (s->packet_type == SW_HELLO && s->payload_seen < sizeof s->hello) {
            unsigned copy = sizeof s->hello - s->payload_seen;
            if (copy > take) copy = take;
            memcpy(s->hello + s->payload_seen, data, copy);
        }
        s->payload_seen += take;
        s->payload_left -= take;
        data += take;
        length -= take;

        if (!s->payload_left) finish_packet(s);
    }
    return 0;
}

static int poll_stream(void) {
    struct pollfd pfd;
    pfd.fd = stream_fd;
    pfd.events = POLLIN;
    pfd.revents = 0;

    int ready = poll(&pfd, 1, 10);
    if (ready < 0) return -1;
    if (!ready) return 0;
    if (pfd.revents & (POLLERR | POLLNVAL)) return -1;

    u8 buffer[4096];
    for (;;) {
        int n = (int)recv(stream_fd, buffer, sizeof buffer, MSG_DONTWAIT);
        if (n == 0) return -1;
        if (n < 0) {
            if (errno == EWOULDBLOCK || errno == EAGAIN) break;
            if (errno == EINTR) continue;
            return -1;
        }
        if (consume_stream_bytes(&stream_state, buffer, (unsigned)n) < 0)
            return -1;
    }
    if (pfd.revents & POLLHUP) return -1;
    return 0;
}

static void draw_connected(void) {
    wup_screen();
    gfx_vgrad24(0, 0, GFX_W, GFX_H, C24(9, 45, 65), C24(4, 12, 24));
    gfx_text_c(&font_big, GFX_W / 2, 82, "FRAME TAP U", RGB(255, 255, 255));
    gfx_text_c(&font_body, GFX_W / 2, 124, "SWITCH CONNECTION", RGB(110, 195, 255));

    if (stream_state.hello_seen) {
        char line[80];
        snprintf(line, sizeof line, "%lu x %lu  |  %lu fps",
                 (unsigned long)stream_state.width,
                 (unsigned long)stream_state.height,
                 (unsigned long)(stream_state.fps_den ?
                     stream_state.fps_num / stream_state.fps_den : 0));
        gfx_text_c(&font_body, GFX_W / 2, 220, line, RGB(255, 255, 255));
        snprintf(line, sizeof line, "Audio: %lu Hz / %lu channels",
                 (unsigned long)stream_state.audio_rate,
                 (unsigned long)stream_state.audio_channels);
        gfx_text_c(&font_body, GFX_W / 2, 260, line, RGB(200, 220, 240));
        gfx_text_c(&font_body, GFX_W / 2, 320,
                   "Stream packets are arriving; playback is not implemented yet.",
                   RGB(255, 195, 125));
    } else {
        gfx_text_c(&font_body, GFX_W / 2, 230,
                   "TCP connected. Waiting for Switch stream...",
                   RGB(220, 225, 238));
    }

    gfx_text_c(&font_body, GFX_W / 2, 410,
               "Press B to disconnect  |  HOME to exit",
               RGB(185, 195, 215));
    gfx_present_all();
}

int main(void) {
    wup_screen();
    net_ok = wup_net_init() == 0;
    if (!net_ok)
        set_status("Wi-Fi is not ready. Join a network in the Homebrew Menu.");

    u32 last_draw = 0;
    unsigned held = wup_buttons();

    for (;;) {
        wup_sleep(16);
        u32 now = wup_us() / 1000u;
        unsigned buttons = wup_buttons();
        unsigned pressed = buttons & ~held;
        held = buttons;

        if (pressed & WUP_HOME) break;

        if (stream_fd >= 0) {
            if (pressed & WUP_B) {
                close(stream_fd);
                stream_fd = -1;
                set_status("Disconnected. Enter the Switch IP address.");
            } else if (poll_stream() < 0) {
                close(stream_fd);
                stream_fd = -1;
                set_status("Stream disconnected. Check the sender and reconnect.");
            }

            if (stream_fd >= 0) {
                if (now - last_draw >= 250) {
                    draw_connected();
                    last_draw = now;
                }
                continue;
            }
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

    if (stream_fd >= 0) close(stream_fd);
    return 0;
}
