/* Presentation layer: turn Game state into ANSI text; no peripheral access. */
#include "game_view.h"
#include <stdio.h>

#define VIEW_LABEL_PROGRESS "\033[1;37mPROGRESS\033[0m"
#define VIEW_LABEL_ZONE     "\033[1;37mZONE\033[0m    "
#define VIEW_LABEL_POINTER  "\033[1;37mPOINTER\033[0m "
#define VIEW_LABEL_SHAKE    "\033[1;37mSHAKE\033[0m    "
#define VIEW_LABEL_SKILLS   "\033[1;37mSKILLS\033[0m  "

static const char shake_bars[] = "||||";

static const char *state_text(GameState state)
{
    const char *text;
    switch (state) {
    case GAME_WAIT_START: text = "Press START to begin"; break;
    case GAME_WAIT_RELEASE: text = "Release START, or press and hold POUR for A"; break;
    case GAME_POUR_READY: text = "Press and hold POUR for the next ingredient"; break;
    case GAME_POURING: text = "Pouring - release POUR to confirm"; break;
    case GAME_STIR: text = "Stir - press SKILL while pointer is inside the zone"; break;
    case GAME_HEAT: text = "Heat - turn the potentiometer to follow the moving zone"; break;
    case GAME_RESULT: text = "Round complete - press START for another"; break;
    default: text = "Unknown state"; break;
    }
    return text;
}

static void build_tracks(const Game *g, char *progress, char *zone,
    char *pointer, uint32_t *percent)
{
    uint32_t i;
    bool show_zone;
    *percent = Game_ProgressPercent(g);
    /* During STIR, keep the target hidden for the audible warning delay. */
    show_zone = (g->state == GAME_HEAT)
        || ((g->state == GAME_STIR) && g->check_active
            && ((g->stage_ms - g->check_start_ms)
                >= GAME_SKILL_START_DELAY_MS));
    for (i = 0U; i < GAME_BAR_WIDTH; ++i) {
        progress[i] = (i < ((*percent * GAME_BAR_WIDTH) / 100U)) ? '#' : '_';
        zone[i] = '_';
        if (show_zone && (i >= g->zone_start)
            && (i < ((uint32_t)g->zone_start + g->zone_width))) {
            zone[i] = ((g->state == GAME_STIR)
                && (i >= ((uint32_t)g->zone_start + 3U))
                && (i <= ((uint32_t)g->zone_start + 5U))) ? 'x' : '#';
        }
        pointer[i] = (show_zone && (i == g->pointer)) ? '^' : ' ';
    }
    progress[GAME_BAR_WIDTH] = '\0';
    zone[GAME_BAR_WIDTH] = '\0';
    pointer[GAME_BAR_WIDTH] = '\0';
}

bool GameView_IsLive(const Game *g)
{
    return (g->state == GAME_POURING) || (g->state == GAME_STIR)
        || (g->state == GAME_HEAT);
}

size_t GameView_Format(const Game *g, char *buffer, size_t capacity)
{
    char progress[GAME_BAR_WIDTH + 1U];
    char zone[GAME_BAR_WIDTH + 1U];
    char pointer[GAME_BAR_WIDTH + 1U];
    uint32_t percent;
    uint32_t filled;
    uint8_t shake_level;
    const GameRecipe *recipe = Game_GetRecipe(g);
    const char *result = (g->state == GAME_RESULT)
        ? Game_FailureText(g->failure) : "-";
    const char *result_color = (g->state != GAME_RESULT) ? "\033[2;37m"
        : ((g->failure == GAME_FAIL_NONE) ? "\033[1;32m" : "\033[1;31m");
    int count;

    build_tracks(g, progress, zone, pointer, &percent);
    filled = (percent * GAME_BAR_WIDTH) / 100U;
    shake_level = (g->state == GAME_STIR)
        ? ((g->vibration_level > 4U) ? 4U : g->vibration_level) : 0U;
    /* A state transition redraws the whole dashboard and resets the cursor;
     * steady-state animation uses FormatLive() to avoid scrolling the terminal.
     */
    count = snprintf(buffer, capacity,
        "\033[0m\033[2J\033[H"
        "\033[1;36m============================================================\033[0m\r\n"
        "\033[1;36m       CHEMICAL MIXING CHALLENGE\033[0m\r\n"
        "\033[1;36m============================================================\033[0m\r\n"
        "\033[1;33mPHASE\033[0m    %s\r\n"
        "\033[1;37mRECIPE\033[0m   %s\r\n"
        "\033[1;37mTARGET\033[0m   A %lu.%03lu g   B %lu.%03lu g\r\n"
        "\033[1;37mAMOUNT\033[0m   A %lu.%03lu g   B %lu.%03lu g\r\n"
        "\r\n"
        VIEW_LABEL_PROGRESS " [\033[1;32m%.*s\033[2;37m%.*s\033[0m] %3lu%%\r\n"
        VIEW_LABEL_ZONE "[\033[1;33m%s\033[0m]\r\n"
        VIEW_LABEL_POINTER "[\033[1;36m%s\033[0m]\r\n"
        VIEW_LABEL_SHAKE "[\033[1;32m%.*s\033[2;37m%.*s\033[0m] %u/4\r\n"
        VIEW_LABEL_SKILLS "Checks %u/%u  |  Hits %u  |  Perfect %u  |  Cue "
            "\033[1;33m%s\033[0m\r\n"
        "\033[1;37mRECORD\033[0m   Score %lu  |  Best %lu  |  Played %lu  |  Passed %lu\r\n"
        "\033[1;37mRESULT\033[0m   %s%s\033[0m\r\n"
        "\033[16;1H",
        state_text(g->state), recipe->name,
        (unsigned long)(recipe->target_mg[0] / 1000U),
        (unsigned long)(recipe->target_mg[0] % 1000U),
        (unsigned long)(recipe->target_mg[1] / 1000U),
        (unsigned long)(recipe->target_mg[1] % 1000U),
        (unsigned long)(g->poured_mg[0] / 1000U),
        (unsigned long)(g->poured_mg[0] % 1000U),
        (unsigned long)(g->poured_mg[1] / 1000U),
        (unsigned long)(g->poured_mg[1] % 1000U),
        (int)filled, progress, (int)(GAME_BAR_WIDTH - filled), progress + filled,
        (unsigned long)percent, zone, pointer,
        (int)shake_level, shake_bars, (int)(4U - shake_level),
        shake_bars + shake_level, (unsigned int)shake_level,
        (unsigned int)g->checks_done, (unsigned int)GAME_SKILL_COUNT,
        (unsigned int)g->hits, (unsigned int)g->perfects,
        g->cue_active ? "BEEP" : "-", (unsigned long)g->score,
        (unsigned long)g->stats.high_score, (unsigned long)g->stats.rounds,
        (unsigned long)g->stats.successes, result_color, result);
    return ((count < 0) || ((size_t)count >= capacity)) ? 0U : (size_t)count;
}

size_t GameView_FormatLive(const Game *g, char *buffer, size_t capacity)
{
    char progress[GAME_BAR_WIDTH + 1U];
    char zone[GAME_BAR_WIDTH + 1U];
    char pointer[GAME_BAR_WIDTH + 1U];
    uint32_t percent;
    uint32_t filled;
    uint8_t shake_level;
    int count;

    if (!GameView_IsLive(g)) { return 0U; }
    build_tracks(g, progress, zone, pointer, &percent);
    shake_level = (g->state == GAME_STIR)
        ? ((g->vibration_level > 4U) ? 4U : g->vibration_level) : 0U;
    /* These row numbers match Format() above: only amount changes while
     * pouring; game bars and skill status change while stirring/heating.
     */
    if (g->state == GAME_POURING) {
        count = snprintf(buffer, capacity,
            "\033[7;1H\033[2K\033[1;37mAMOUNT\033[0m   A %lu.%03lu g   B %lu.%03lu g\r\n"
            "\033[16;1H",
            (unsigned long)(g->poured_mg[0] / 1000U),
            (unsigned long)(g->poured_mg[0] % 1000U),
            (unsigned long)(g->poured_mg[1] / 1000U),
            (unsigned long)(g->poured_mg[1] % 1000U));
    } else {
        filled = (percent * GAME_BAR_WIDTH) / 100U;
        count = snprintf(buffer, capacity,
            "\033[9;1H\033[2K" VIEW_LABEL_PROGRESS
                " [\033[1;32m%.*s\033[2;37m%.*s\033[0m] %3lu%%\r\n"
            "\033[10;1H\033[2K" VIEW_LABEL_ZONE "[\033[1;33m%s\033[0m]\r\n"
            "\033[11;1H\033[2K" VIEW_LABEL_POINTER "[\033[1;36m%s\033[0m]\r\n"
            "\033[12;1H\033[2K" VIEW_LABEL_SHAKE
                "[\033[1;32m%.*s\033[2;37m%.*s\033[0m] %u/4\r\n"
            "\033[13;1H\033[2K" VIEW_LABEL_SKILLS
                "Checks %u/%u  |  Hits %u  |  Perfect %u  |  Cue "
                "\033[1;33m%s\033[0m\r\n"
            "\033[16;1H",
            (int)filled, progress, (int)(GAME_BAR_WIDTH - filled), progress + filled,
            (unsigned long)percent, zone, pointer,
            (int)shake_level, shake_bars, (int)(4U - shake_level),
            shake_bars + shake_level, (unsigned int)shake_level,
            (unsigned int)g->checks_done, (unsigned int)GAME_SKILL_COUNT,
            (unsigned int)g->hits, (unsigned int)g->perfects,
            g->cue_active ? "BEEP" : "-");
    }
    return ((count < 0) || ((size_t)count >= capacity)) ? 0U : (size_t)count;
}
