/*
 * Frame Tap U WUP
 * WUP-010 GamePad standalone receiver.
 *
 * Milestone 0.2.0:
 * - takes over the Homebrew Menu's Wi-Fi connection;
 * - broadcasts the WUP Stream v3 discovery beacon on UDP 50001;
 * - listens for v3 sender hello packets on UDP 50000;
 * - reports GamePad input and refresh timing to the connected sender.
 *
 * Video, audio playback, and Switch-specific protocol adaptation are not implemented yet.
 */
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include "wup.h"

WUP_APP("Frame Tap U WUP");

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define PAD_PORT 50000
#define DISCOVERY_PORT 50001
#define HELLO_SIZE 32
#define INPUT_SIZE (8 + 128)

static int net_ok;
static int sock = -1;
static int connected;
static struct sockaddr_in peer;
static char peer_name[25];
static u32 last_peer_ms;
static u32 last_beacon_ms;
static u32 last_input_ms;
static u32 last_draw_ms;
static u16 input_seq;

static u32 now_ms(void) {
    return wup_us() / 1000u;
}

static void draw_screen(const char *status, const char *detail, u32 now) {
    (void)now;
    wup_screen();
    gfx_vgrad24(0, 0, GFX_W, GFX_H,
                C24(18, 38, 78),
                C24(5, 9, 22));

    gfx_text_c(&font_big, GFX_W / 2, 92,
               "FRAME TAP U",
               RGB(255, 255, 255));

    gfx_text_c(&font_body, GFX_W / 2, 137,
               "WUP EDITION  |  NETWORK TEST",
               RGB(110, 195, 255));

    gfx_text_c(&font_body, GFX_W / 2, 215,
               status,
               connected ? RGB(115, 235, 160) : RGB(255, 205, 125));

    gfx_text_c(&font_body, GFX_W / 2, 255,
               detail,
               RGB(220, 225, 238));

    if (net_ok) {
        gfx_text_c(&font_body, GFX_W / 2, 315,
                   wup_net_ip_str(),
                   RGB(150, 190, 255));
    } else {
        gfx_text_c(&font_body, GFX_W / 2, 315,
                   "Wi-Fi unavailable",
                   RGB(255, 130, 130));
    }

    gfx_text_c(&font_body, GFX_W / 2, 382,
               connected ? "HOME: return to Homebrew Menu" :
                           "B: return to Homebrew Menu",
               RGB(185, 195, 215));

    gfx_present_all();
}

static int open_network(void) {
    if (wup_net_init() < 0) {
        wup_log("Frame Tap U WUP: Wi-Fi handoff unavailable\n");
        return -1;
    }

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        wup_log("Frame Tap U WUP: UDP socket failed\n");
        return -1;
    }

    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof yes);

    struct sockaddr_in local;
    memset(&local, 0, sizeof local);
    local.sin_family = AF_INET;
    local.sin_port = htons(PAD_PORT);
    local.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(fd, (const struct sockaddr *)&local, sizeof local) < 0) {
        wup_log("Frame Tap U WUP: UDP bind on port 50000 failed\n");
        return -1;
    }

    sock = fd;
    wup_log("Frame Tap U WUP: network discovery ready\n");
    return 0;
}

static void send_beacon(void) {
    static const u8 beacon[4] = { 'B', 3, 0, 0 };
    struct sockaddr_in to;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons(DISCOVERY_PORT);
    to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    sendto(sock, beacon, sizeof beacon, 0,
           (const struct sockaddr *)&to, sizeof to);
}

/* WUP Stream v3 input packet: I, flags, refresh clock, backlight, padding, 128-byte input report. */
static void send_input_report(u32 now) {
    const volatile u8 *report = wup_input_report();
    u16 seq = (u16)(report[0] | ((u16)report[1] << 8));

    if (seq == input_seq && now - last_input_ms < 20) return;

    u8 packet[INPUT_SIZE] = { 'I', 1 };
    u32 since_refresh = wup_us_since_vblank();
    packet[2] = (u8)since_refresh;
    packet[3] = (u8)(since_refresh >> 8);
    packet[4] = 0; /* Leave the GamePad backlight setting unchanged. */

    for (int i = 0; i < 128; i++) packet[8 + i] = report[i];

    sendto(sock, packet, sizeof packet, 0,
           (const struct sockaddr *)&peer, sizeof peer);
    input_seq = seq;
    last_input_ms = now;
}

static void receive_packets(u32 now) {
    u8 packet[1536] __attribute__((aligned(4)));

    for (;;) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof from;
        int n = (int)recvfrom(sock, packet, sizeof packet, MSG_DONTWAIT,
                              (struct sockaddr *)&from, &from_len);
        if (n <= 0) break;

        if (!connected) {
            if (n < HELLO_SIZE || packet[0] != 'H' || packet[1] != 3)
                continue;

            peer = from;
            connected = 1;
            last_peer_ms = now;
            memcpy(peer_name, packet + 8, 24);
            peer_name[24] = 0;
            wup_log("Frame Tap U WUP: compatible WUP Stream v3 sender found\n");
            continue;
        }

        if (from.sin_addr.s_addr != peer.sin_addr.s_addr ||
            from.sin_port != peer.sin_port)
            continue;

        last_peer_ms = now;

        /* The sender's H packet is its keepalive and may update its display name. */
        if (n >= HELLO_SIZE && packet[0] == 'H' && packet[1] == 3) {
            memcpy(peer_name, packet + 8, 24);
            peer_name[24] = 0;
        }

        /*
         * Incoming V/A packets are deliberately not consumed in this milestone.
         * The next milestone adds packet assembly, H.264 hardware decode and audio.
         */
    }
}

int main(void) {
    wup_screen();
    draw_screen("Starting network...", "Taking over the Wi-Fi connection", 0);

    net_ok = open_network() == 0;
    if (!net_ok) {
        draw_screen("Network unavailable",
                    "Connect the GamePad to Wi-Fi in the Homebrew Menu",
                    now_ms());
    }

    u32 held = wup_buttons();

    for (;;) {
        wup_sleep(10);
        u32 now = now_ms();
        unsigned buttons = wup_buttons();
        unsigned pressed = buttons & ~held;
        held = buttons;

        if (!net_ok) {
            if ((pressed & WUP_B) || (pressed & WUP_HOME)) break;
            continue;
        }

        receive_packets(now);

        if (connected && now - last_peer_ms > 1500) {
            connected = 0;
            peer_name[0] = 0;
            last_input_ms = 0;
            wup_log("Frame Tap U WUP: sender timed out\n");
        }

        if (!connected) {
            if (now - last_beacon_ms >= 1000) {
                send_beacon();
                last_beacon_ms = now;
            }
            if (pressed & (WUP_B | WUP_HOME)) break;
        } else {
            send_input_report(now);
            if (pressed & WUP_HOME) break;
        }

        if (now - last_draw_ms >= 250) {
            if (!connected) {
                draw_screen("Waiting for compatible sender",
                            "WUP Stream v3 discovery is active",
                            now);
            } else {
                char detail[96] = "Sender connected";
                if (peer_name[0]) {
                    /* Keep the display string bounded and avoid formatting-library dependencies. */
                    int i = 0;
                    const char prefix[] = "Connected: ";
                    for (; prefix[i] && i < 80; i++) detail[i] = prefix[i];
                    for (int j = 0; peer_name[j] && i < 94; j++, i++)
                        detail[i] = peer_name[j];
                    detail[i] = 0;
                }
                draw_screen("Sender detected", detail, now);
            }
            last_draw_ms = now;
        }
    }

    if (sock >= 0) {
        close(sock);
        sock = -1;
    }
    return 0;
}
