
#include <vita2d.h>
#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/kernel/processmgr.h>

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    SceCtrlData pad;
    vita2d_init();

    vita2d_set_clear_color(RGBA8(12, 18, 34, 255));

    vita2d_pgf *font = vita2d_load_default_pgf();

    while (1) {
        sceCtrlPeekBufferPositive(0, &pad, 1);

        if (pad.buttons & SCE_CTRL_CIRCLE) {
            break;
        }

        vita2d_start_drawing();
        vita2d_clear_screen();

        vita2d_draw_rectangle(
            80, 100, 800, 344,
            RGBA8(30, 50, 90, 255)
        );

        vita2d_draw_rectangle(
            100, 120, 760, 304,
            RGBA8(12, 18, 34, 255)
        );

        if (font) {
            vita2d_pgf_draw_text(
                font, 260, 245,
                RGBA8(255, 255, 255, 255),
                1.5f,
                "DEEP SPACE WAIFU"
            );

            vita2d_pgf_draw_text(
                font, 330, 290,
                RGBA8(120, 180, 255, 255),
                1.0f,
                "PS VITA PORT - INITIAL BUILD"
            );

            vita2d_pgf_draw_text(
                font, 350, 370,
                RGBA8(180, 180, 180, 255),
                0.9f,
                "Press CIRCLE to exit"
            );
        }

        vita2d_end_drawing();
        vita2d_swap_buffers();

        sceDisplayWaitVblankStart();
    }

    if (font) {
        vita2d_free_pgf(font);
    }

    vita2d_fini();
    sceKernelExitProcess(0);

    return 0;
}
