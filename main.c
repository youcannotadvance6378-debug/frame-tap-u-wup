/*
 * Frame Tap U WUP
 * Initial application scaffold for the WUP-010 GamePad.
 *
 * This placeholder UI confirms the application entry point only.
 * Streaming, decoding, audio, and controller input are not implemented.
 */
#include "wup.h"

WUP_APP("Frame Tap U WUP");

int main(void) {
    wup_screen();

    gfx_vgrad24(0, 0, GFX_W, GFX_H,
                C24(18, 38, 78),
                C24(5, 9, 22));

    gfx_text_c(&font_big, GFX_W / 2, 150,
               "FRAME TAP U",
               RGB(255, 255, 255));

    gfx_text_c(&font_body, GFX_W / 2, 205,
               "WUP EDITION",
               RGB(110, 195, 255));

    gfx_text_c(&font_body, GFX_W / 2, 275,
               "Initial development build",
               RGB(215, 220, 235));

    gfx_text_c(&font_body, GFX_W / 2, 310,
               "Streaming is not implemented yet",
               RGB(255, 190, 130));

    gfx_text_c(&font_body, GFX_W / 2, 390,
               "Press B to return to the Homebrew Menu",
               RGB(185, 195, 215));

    gfx_present_all();

    while (wup_buttons() & WUP_B) {
        wup_sleep(16);
    }

    while (!(wup_buttons() & WUP_B)) {
        wup_sleep(16);
    }

    return 0;
}
