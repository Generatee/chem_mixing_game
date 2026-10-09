/* Composition root: initialize drivers, pass samples through the game, and
 * send state-dependent outputs and terminal frames back through the Board API.
 */
#include "game.h"
#include "game_view.h"
#include "board.h"

int main(void)
{
    static Game game;
    static char frame[GAME_VIEW_CAPACITY];
    BoardSample sample;
    uint32_t last_frame_ms = 0U;
    bool pending_frame = true;
    Game_Init(&game, 1U, 0U);
    if (!Board_Init()) {
        /* A target build has a register-backed driver; fail closed otherwise. */
        for (;;) { }
    }
    for (;;) {
        if (Board_NextSample(&sample)) {
            /* Translate the hardware-neutral Board sample into Application
             * input; the game never sees GPIO registers or ISR calls.
             */
            GameInput input;
            GameState previous = game.state;
            uint8_t previous_step = game.step_index;
            uint8_t previous_double_hit_mask = game.double_hit_mask;
            input.now_ms = sample.timestamp_ms;
            input.button_id = GAME_BUTTON_ID_NONE;
            input.adc = sample.adc;
            input.adc_valid = sample.adc_valid;
            input.vibration_level = sample.vibration_level;
            input.button = GAME_BUTTON_NONE;
            if (sample.event == BOARD_BUTTON_EVENT_PRESS) { input.button = GAME_BUTTON_PRESS; }
            else if (sample.event == BOARD_BUTTON_EVENT_RELEASE) { input.button = GAME_BUTTON_RELEASE; }
            switch (sample.button_id) {
            case BOARD_BUTTON_START: input.button_id = GAME_BUTTON_ID_START; break;
            case BOARD_BUTTON_POUR: input.button_id = GAME_BUTTON_ID_POUR; break;
            case BOARD_BUTTON_SKILL: input.button_id = GAME_BUTTON_ID_SKILL; break;
            case BOARD_BUTTON_CANCEL: input.button_id = GAME_BUTTON_ID_CANCEL; break;
            default: input.button_id = GAME_BUTTON_ID_NONE; break;
            }
            Game_Update(&game, &input);
            /* Keep LEDs and buzzer as outputs of the current game state. */
            Board_SetIndicators((game.state != GAME_WAIT_START) && (game.state != GAME_RESULT),
                (game.state == GAME_RESULT) && (game.failure == GAME_FAIL_NONE),
                (game.state == GAME_RESULT) && (game.failure != GAME_FAIL_NONE), game.cue_active);
            Board_SetBuzzer(game.cue_active);
            {
                GameOutput output;
                Game_GetOutput(&game, &output);
                Board_SetRgb(output.red, output.green, output.blue);
            }
            /* State changes get a clean full redraw; otherwise animate only
             * changing rows every 50 ms to keep UART traffic bounded.
             */
            pending_frame = pending_frame || (previous != game.state)
                || (previous_step != game.step_index);
            /* Show the first DOUBLE hit immediately, without waiting for
             * the next regular 50 ms live frame. */
            if (pending_frame || (GameView_IsLive(&game)
                && (((sample.timestamp_ms - last_frame_ms) >= 50U)
                    || ((game.state == GAME_STIR) && (game.zone_count > 1U)
                        && (previous_double_hit_mask != game.double_hit_mask))))) {
                size_t size = pending_frame
                    ? GameView_Format(&game, frame, sizeof(frame))
                    : GameView_FormatLive(&game, frame, sizeof(frame));
                /* Board_TryWrite copies accepted bytes to its TX ring, so the
                 * same frame buffer can be reused on the next loop iteration.
                 */
                if ((size > 0U) && Board_TryWrite(frame, size)) {
                    pending_frame = false;
                    last_frame_ms = sample.timestamp_ms;
                }
            }
        }
    }
}
