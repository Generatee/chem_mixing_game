/* Terminal presentation only: no peripheral access and no gameplay decisions. */
#include "game_view.h"
#include <stdio.h>

#define VIEW_POUR_BAR_MAX_MG 30000U
#define VIEW_ROW_AMOUNT 14U
#define VIEW_ROW_DETAIL 15U
#define VIEW_ROW_PROGRESS 16U
#define VIEW_ROW_ZONE 17U
#define VIEW_ROW_POINTER 18U
#define VIEW_ROW_SHAKE 19U
#define VIEW_ROW_SKILLS 20U
#define VIEW_ROW_CURSOR 23U

static const char shake_bars[] = "||||";

static const char *state_text(const Game *g)
{
    switch (g->state) {
    case GAME_WAIT_START: return "Press START to begin a randomized recipe";
    case GAME_WAIT_RELEASE: return "Release START, or hold POUR to measure ingredient";
    case GAME_POUR_READY: return "Hold POUR to measure; release once to confirm";
    case GAME_POURING: return "Pouring - release POUR to lock the amount";
    case GAME_STIR: return "Stir - shake the bottle and hit the skill zones";
    case GAME_HEAT: return "Heat - turn the potentiometer to follow the moving zone";
    case GAME_TITRATE: return "Titration - hold POUR, shake to mix, watch RGB, press SKILL";
    case GAME_RESULT: return "Round complete - press START for another";
    default: return "Unknown state";
    }
}

static const char *stir_pattern_text(GameStirPattern pattern)
{
    switch (pattern) {
    case GAME_STIR_NORMAL: return "NORMAL";
    case GAME_STIR_REVERSE: return "REVERSE";
    case GAME_STIR_DOUBLE: return "DOUBLE";
    default: return "?";
    }
}

static const char *heat_pattern_text(GameHeatPattern pattern)
{
    switch (pattern) {
    case GAME_HEAT_SMOOTH: return "SMOOTH";
    case GAME_HEAT_DART: return "DART";
    case GAME_HEAT_FAST: return "FAST";
    default: return "?";
    }
}

static size_t format_step_description(const GameRecipe *recipe, const GameStep *step,
    char *buffer, size_t capacity)
{
    int n;
    switch (step->type) {
    case GAME_STEP_POUR: {
        const char *name = (step->config.pour.ingredient < 2U)
            ? recipe->ingredient_names[step->config.pour.ingredient] : NULL;
        n = snprintf(buffer, capacity, "POUR %c %s  ~%lu.%03lu g  flow %u mg/ms",
            (char)('A' + step->config.pour.ingredient),
            (name != NULL) ? name : "?",
            (unsigned long)(step->config.pour.target_mg / 1000U),
            (unsigned long)(step->config.pour.target_mg % 1000U),
            (unsigned int)step->config.pour.flow_mg_per_ms);
        break;
    }
    case GAME_STEP_STIR:
        n = snprintf(buffer, capacity, "STIR %s  min %u checks",
            stir_pattern_text(step->config.stir.pattern),
            (unsigned int)((step->config.stir.skill_checks < GAME_STIR_MIN_CHECKS)
                ? GAME_STIR_MIN_CHECKS : step->config.stir.skill_checks));
        break;
    case GAME_STEP_HEAT:
        n = snprintf(buffer, capacity, "HEAT %s", heat_pattern_text(step->config.heat.pattern));
        break;
    case GAME_STEP_TITRATE:
        n = snprintf(buffer, capacity, "TITRATE with %s  hold POUR, watch RGB, then SKILL",
            (recipe->titrant_name != NULL) ? recipe->titrant_name : "titrant");
        break;
    default:
        n = snprintf(buffer, capacity, "Unknown step");
        break;
    }
    return ((n < 0) || ((size_t)n >= capacity)) ? 0U : (size_t)n;
}

static bool is_pour_state(GameState state)
{
    return (state == GAME_WAIT_RELEASE) || (state == GAME_POUR_READY)
        || (state == GAME_POURING);
}

static void mark_zone(char *zone, uint32_t start, uint32_t width)
{
    uint32_t i;
    for (i = start; (i < start + width) && (i < GAME_BAR_WIDTH); ++i) {
        zone[i] = (((i - start) >= 3U) && ((i - start) <= 5U)) ? 'x' : '#';
    }
}

static void build_tracks(const Game *g, char *progress, char *zone, char *pointer,
    uint32_t *percent, uint32_t *filled_cells, uint32_t *target_cell)
{
    uint32_t i;
    bool show_zone = false;
    *target_cell = GAME_BAR_WIDTH;
    if (is_pour_state(g->state)) {
        uint32_t amount_mg = g->step_poured_mg;
        *percent = (g->step_target_mg > 0U)
            ? (uint32_t)(((uint64_t)amount_mg * 100ULL) / g->step_target_mg) : 0U;
        *filled_cells = (uint32_t)(((uint64_t)amount_mg * GAME_BAR_WIDTH)
            / VIEW_POUR_BAR_MAX_MG);
        if (*filled_cells > GAME_BAR_WIDTH) { *filled_cells = GAME_BAR_WIDTH; }
        *target_cell = (uint32_t)(((uint64_t)g->step_target_mg * GAME_BAR_WIDTH)
            / VIEW_POUR_BAR_MAX_MG);
    } else {
        *percent = Game_ProgressPercent(g);
        *filled_cells = (*percent * GAME_BAR_WIDTH) / 100U;
    }

    if (g->state == GAME_HEAT) {
        show_zone = true;
    } else if ((g->state == GAME_STIR) && g->check_active
        && ((g->stage_ms - g->check_start_ms) >= GAME_SKILL_START_DELAY_MS)) {
        show_zone = true;
    }

    for (i = 0U; i < GAME_BAR_WIDTH; ++i) {
        progress[i] = (i == *target_cell) ? '|' : ((i < *filled_cells) ? '#' : '_');
        zone[i] = '_';
        pointer[i] = (show_zone && (i == g->pointer)) ? '^' : ' ';
    }
    if (show_zone) {
        /* A hit DOUBLE zone disappears while the other remains available. */
        if ((g->state != GAME_STIR) || (g->zone_count <= 1U)
            || ((g->double_hit_mask & 1U) == 0U)) {
            mark_zone(zone, g->zone_start, g->zone_width);
        }
        if ((g->state == GAME_STIR) && (g->zone_count > 1U)
            && ((g->double_hit_mask & 2U) == 0U)) {
            mark_zone(zone, g->zone2_start, g->zone2_width);
        }
    }
    progress[GAME_BAR_WIDTH] = '\0';
    zone[GAME_BAR_WIDTH] = '\0';
    pointer[GAME_BAR_WIDTH] = '\0';
}

static size_t format_progress_line(const Game *g, const char *bar,
    uint32_t percent, uint32_t filled_cells, uint32_t target_cell,
    char *buffer, size_t capacity)
{
    int count;
    if (is_pour_state(g->state) && (target_cell < GAME_BAR_WIDTH)) {
        uint32_t before_filled = (filled_cells < target_cell) ? filled_cells : target_cell;
        uint32_t before_empty = target_cell - before_filled;
        uint32_t after_start = target_cell + 1U;
        uint32_t after_capacity = GAME_BAR_WIDTH - after_start;
        uint32_t after_filled = (filled_cells > after_start) ? (filled_cells - after_start) : 0U;
        uint32_t after_empty;
        if (after_filled > after_capacity) { after_filled = after_capacity; }
        after_empty = after_capacity - after_filled;
        count = snprintf(buffer, capacity,
            "PROGRESS %c [\033[1;32m%.*s\033[2;37m%.*s\033[1;33m|"
            "\033[1;32m%.*s\033[2;37m%.*s\033[0m] %3lu%%",
            (char)('A' + g->ingredient), (int)before_filled, bar,
            (int)before_empty, bar + before_filled, (int)after_filled, bar + after_start,
            (int)after_empty, bar + after_start + after_filled, (unsigned long)percent);
    } else {
        count = snprintf(buffer, capacity,
            "PROGRESS [\033[1;32m%.*s\033[2;37m%.*s\033[0m] %3lu%%",
            (int)filled_cells, bar, (int)(GAME_BAR_WIDTH - filled_cells),
            bar + filled_cells, (unsigned long)percent);
    }
    return ((count < 0) || ((size_t)count >= capacity)) ? 0U : (size_t)count;
}

static size_t format_detail(const Game *g, char *buffer, size_t capacity)
{
    int n;
    if (g->state == GAME_RESULT) {
        n = snprintf(buffer, capacity, "Round complete; press START to continue");
    } else if (g->state == GAME_TITRATE) {
        n = snprintf(buffer, capacity, "Add %s with POUR | shake | RGB color | SKILL confirms",
            Game_GetRecipe(g)->titrant_name);
    } else if (g->state == GAME_STIR) {
        n = snprintf(buffer, capacity, "SHAKE to build progress | press SKILL on # (perfect on x)");
    } else if (g->state == GAME_HEAT) {
        n = snprintf(buffer, capacity, "Turn potentiometer to follow the moving zone");
    } else if (is_pour_state(g->state)) {
        const GameStep *step = Game_GetCurrentStep(g);
        const GameRecipe *recipe = Game_GetRecipe(g);
        n = snprintf(buffer, capacity, "Pour %c %s at %u mg/ms; release POUR to confirm",
            (char)('A' + g->ingredient), recipe->ingredient_names[g->ingredient],
            (unsigned int)step->config.pour.flow_mg_per_ms);
    } else {
        n = snprintf(buffer, capacity, "Waiting for START");
    }
    return ((n < 0) || ((size_t)n >= capacity)) ? 0U : (size_t)n;
}

static uint32_t recipe_skill_check_total(const GameRecipe *recipe)
{
    uint32_t total = 0U;
    uint32_t i;
    for (i = 0U; i < recipe->step_count; ++i) {
        if (recipe->steps[i].type == GAME_STEP_STIR) {
            uint8_t checks = recipe->steps[i].config.stir.skill_checks;
            total += (checks < GAME_STIR_MIN_CHECKS) ? GAME_STIR_MIN_CHECKS : checks;
        }
    }
    return total;
}

static void append_line(char *buffer, size_t capacity, size_t *used, const char *line)
{
    size_t remaining = (*used < capacity) ? (capacity - *used) : 0U;
    int n;
    if (remaining == 0U) { return; }
    n = snprintf(buffer + *used, remaining, "%s\r\n", line);
    if ((n > 0) && ((size_t)n < remaining)) { *used += (size_t)n; }
    else { *used = capacity; }
}

bool GameView_IsLive(const Game *g)
{
    return (g->state == GAME_POURING) || (g->state == GAME_STIR)
        || (g->state == GAME_HEAT) || (g->state == GAME_TITRATE);
}

size_t GameView_Format(const Game *g, char *buffer, size_t capacity)
{
    char line[192];
    char progress[GAME_BAR_WIDTH + 1U];
    char zone[GAME_BAR_WIDTH + 1U];
    char pointer[GAME_BAR_WIDTH + 1U];
    char progress_line[256];
    const GameRecipe *recipe = Game_GetRecipe(g);
    uint32_t percent;
    uint32_t filled;
    uint32_t target;
    uint32_t shown_checks;
    uint32_t shown_check_total;
    uint32_t shown_hits;
    uint32_t shown_perfects;
    uint8_t shake_level = ((g->state == GAME_STIR) || (g->state == GAME_TITRATE))
        ? ((g->vibration_level > 4U) ? 4U : g->vibration_level) : 0U;
    size_t used = 0U;
    uint32_t i;
    int n;
    const char *result = (g->state == GAME_RESULT) ? Game_FailureText(g->failure) : "-";
    const char *result_color = (g->state != GAME_RESULT) ? "\033[2;37m"
        : ((g->failure == GAME_FAIL_NONE) ? "\033[1;32m" : "\033[1;31m");

    shown_checks = (g->state == GAME_STIR) ? g->checks_done : g->round_checks;
    shown_check_total = (g->state == GAME_STIR) ? g->step_check_count
        : recipe_skill_check_total(recipe);
    shown_hits = (g->state == GAME_STIR) ? g->step_hits : g->hits;
    shown_perfects = (g->state == GAME_STIR) ? g->step_perfects : g->perfects;

    if (g->state != GAME_TITRATE) {
        build_tracks(g, progress, zone, pointer, &percent, &filled, &target);
        if (format_progress_line(g, progress, percent, filled, target,
                progress_line, sizeof(progress_line)) == 0U) { return 0U; }
    }
    append_line(buffer, capacity, &used, "\033[0m\033[2J\033[H\033[1;36m============================================================\033[0m");
    append_line(buffer, capacity, &used, "\033[1;36m              CHEMICAL MIXING GAME\033[0m");
    append_line(buffer, capacity, &used, "\033[1;36m============================================================\033[0m");
    n = snprintf(line, sizeof(line), "\033[1;33mPHASE\033[0m   %s", state_text(g));
    if (n < 0 || (size_t)n >= sizeof(line)) { return 0U; }
    append_line(buffer, capacity, &used, line);
    n = snprintf(line, sizeof(line), "\033[1;37mRECIPE\033[0m  %s: %s  |  STEP %u/%u",
        recipe->name, recipe->product_name,
        (unsigned int)((g->step_index < recipe->step_count) ? (g->step_index + 1U) : g->step_index),
        (unsigned int)recipe->step_count);
    if (n < 0 || (size_t)n >= sizeof(line)) { return 0U; }
    append_line(buffer, capacity, &used, line);
    append_line(buffer, capacity, &used, "\033[1;37mRECIPE STEPS\033[0m");
    for (i = 0U; i < GAME_MAX_STEPS; ++i) {
        if (i < recipe->step_count) {
            const GameStep *step = &recipe->steps[i];
            const char *marker = (i < g->step_index) ? "\033[1;32m[x]\033[0m"
                : ((i == g->step_index) && (g->state != GAME_RESULT) ? "\033[1;33m[>]\033[0m"
                    : ((i == g->step_index) && (g->state == GAME_RESULT)
                        && (g->failure != GAME_FAIL_NONE) ? "\033[1;31m[!]\033[0m" : "[ ]"));
            if (format_step_description(recipe, step, line, sizeof(line)) == 0U) { return 0U; }
            {
                char rendered[224];
                n = snprintf(rendered, sizeof(rendered), " %02lu %s %s",
                    (unsigned long)(i + 1U), marker, line);
                if (n < 0 || (size_t)n >= sizeof(rendered)) { return 0U; }
                append_line(buffer, capacity, &used, rendered);
            }
        } else {
            append_line(buffer, capacity, &used, "");
        }
    }

    if (recipe->ingredient_names[1] != NULL) {
        n = snprintf(line, sizeof(line),
            "\033[1;37mTARGET\033[0m  A %s %lu.%03lu g | B %s %lu.%03lu g",
            recipe->ingredient_names[0],
            (unsigned long)(g->target_mg[0] / 1000U), (unsigned long)(g->target_mg[0] % 1000U),
            recipe->ingredient_names[1],
            (unsigned long)(g->target_mg[1] / 1000U), (unsigned long)(g->target_mg[1] % 1000U));
    } else {
        n = snprintf(line, sizeof(line), "\033[1;37mTARGET\033[0m  A %s %lu.%03lu g | TITRANT %s",
            recipe->ingredient_names[0],
            (unsigned long)(g->target_mg[0] / 1000U), (unsigned long)(g->target_mg[0] % 1000U),
            recipe->titrant_name);
    }
    if (n < 0 || (size_t)n >= sizeof(line)) { return 0U; }
    append_line(buffer, capacity, &used, line);
    if (recipe->ingredient_names[1] != NULL) {
        n = snprintf(line, sizeof(line), "\033[1;37mAMOUNT\033[0m  A %lu.%03lu g  |  B %lu.%03lu g",
            (unsigned long)(g->poured_mg[0] / 1000U), (unsigned long)(g->poured_mg[0] % 1000U),
            (unsigned long)(g->poured_mg[1] / 1000U), (unsigned long)(g->poured_mg[1] % 1000U));
    } else {
        n = snprintf(line, sizeof(line), "\033[1;37mAMOUNT\033[0m  A %lu.%03lu g",
            (unsigned long)(g->poured_mg[0] / 1000U), (unsigned long)(g->poured_mg[0] % 1000U));
    }
    if (n < 0 || (size_t)n >= sizeof(line)) { return 0U; }
    append_line(buffer, capacity, &used, line);
    if (format_detail(g, line, sizeof(line)) == 0U) { return 0U; }
    append_line(buffer, capacity, &used, line);
    if (g->state == GAME_TITRATE) {
        append_line(buffer, capacity, &used, "");
        append_line(buffer, capacity, &used, "");
        append_line(buffer, capacity, &used, "");
    } else {
        append_line(buffer, capacity, &used, progress_line);
        n = snprintf(line, sizeof(line), "ZONE    [\033[1;33m%s\033[0m]", zone);
        if (n < 0 || (size_t)n >= sizeof(line)) { return 0U; }
        append_line(buffer, capacity, &used, line);
        n = snprintf(line, sizeof(line), "POINTER [\033[1;36m%s\033[0m]", pointer);
        if (n < 0 || (size_t)n >= sizeof(line)) { return 0U; }
        append_line(buffer, capacity, &used, line);
    }
    n = snprintf(line, sizeof(line), "SHAKE   [\033[1;32m%.*s\033[2;37m%.*s\033[0m] %u/4",
        (int)shake_level, shake_bars, (int)(4U - shake_level), shake_bars + shake_level,
        (unsigned int)shake_level);
    if (n < 0 || (size_t)n >= sizeof(line)) { return 0U; }
    append_line(buffer, capacity, &used, line);
    n = snprintf(line, sizeof(line), "SKILLS  Checks %u (min %u) | Hits %u | Perfect %u | Cue %s",
        (unsigned int)shown_checks, (unsigned int)shown_check_total,
        (unsigned int)shown_hits, (unsigned int)shown_perfects, g->cue_active ? "BEEP" : "-");
    if (n < 0 || (size_t)n >= sizeof(line)) { return 0U; }
    append_line(buffer, capacity, &used, line);
    n = snprintf(line, sizeof(line), "\033[1;37mRECORD\033[0m Score %lu | Best %lu | Played %lu | Passed %lu",
        (unsigned long)g->score, (unsigned long)g->stats.high_score,
        (unsigned long)g->stats.rounds, (unsigned long)g->stats.successes);
    if (n < 0 || (size_t)n >= sizeof(line)) { return 0U; }
    append_line(buffer, capacity, &used, line);
    n = snprintf(line, sizeof(line), "\033[1;37mRESULT\033[0m %s%s\033[0m",
        result_color, result);
    if (n < 0 || (size_t)n >= sizeof(line)) { return 0U; }
    append_line(buffer, capacity, &used, line);
    n = snprintf(line, sizeof(line), "\033[%u;1H", VIEW_ROW_CURSOR);
    if (n < 0 || (size_t)n >= sizeof(line)) { return 0U; }
    append_line(buffer, capacity, &used, line);
    return (used < capacity) ? used : 0U;
}

size_t GameView_FormatLive(const Game *g, char *buffer, size_t capacity)
{
    char progress[GAME_BAR_WIDTH + 1U];
    char zone[GAME_BAR_WIDTH + 1U];
    char pointer[GAME_BAR_WIDTH + 1U];
    char progress_line[256];
    char detail[192];
    uint32_t percent;
    uint32_t filled;
    uint32_t target;
    uint32_t shown_checks;
    uint32_t shown_check_total;
    uint32_t shown_hits;
    uint32_t shown_perfects;
    const GameRecipe *recipe = Game_GetRecipe(g);
    uint8_t shake_level = ((g->state == GAME_STIR) || (g->state == GAME_TITRATE))
        ? ((g->vibration_level > 4U) ? 4U : g->vibration_level) : 0U;
    size_t used = 0U;
    int n;
    if (!GameView_IsLive(g)) { return 0U; }
    shown_checks = (g->state == GAME_STIR) ? g->checks_done : g->round_checks;
    shown_check_total = (g->state == GAME_STIR) ? g->step_check_count
        : recipe_skill_check_total(recipe);
    shown_hits = (g->state == GAME_STIR) ? g->step_hits : g->hits;
    shown_perfects = (g->state == GAME_STIR) ? g->step_perfects : g->perfects;
    if (g->state == GAME_TITRATE) {
        n = snprintf(detail, sizeof(detail), "SHAKE   [\033[1;32m%.*s\033[2;37m%.*s\033[0m] %u/4",
            (int)shake_level, shake_bars, (int)(4U - shake_level), shake_bars + shake_level,
            (unsigned int)shake_level);
        if ((n < 0) || ((size_t)n >= sizeof(detail))) { return 0U; }
        n = snprintf(buffer, capacity, "\033[%u;1H\033[2K%s\r\n\033[%u;1H",
            VIEW_ROW_SHAKE, detail, VIEW_ROW_CURSOR);
        return ((n < 0) || ((size_t)n >= capacity)) ? 0U : (size_t)n;
    }
    build_tracks(g, progress, zone, pointer, &percent, &filled, &target);
    if (format_progress_line(g, progress, percent, filled, target,
            progress_line, sizeof(progress_line)) == 0U) { return 0U; }

    if (is_pour_state(g->state)) {
        if (recipe->ingredient_names[1] != NULL) {
            n = snprintf(buffer, capacity,
                "\033[%u;1H\033[2K\033[1;37mAMOUNT\033[0m A %lu.%03lu g | B %lu.%03lu g\r\n"
                "\033[%u;1H\033[2K%s\r\n\033[%u;1H",
                VIEW_ROW_AMOUNT,
                (unsigned long)(g->poured_mg[0] / 1000U), (unsigned long)(g->poured_mg[0] % 1000U),
                (unsigned long)(g->poured_mg[1] / 1000U), (unsigned long)(g->poured_mg[1] % 1000U),
                VIEW_ROW_PROGRESS, progress_line, VIEW_ROW_CURSOR);
        } else {
            n = snprintf(buffer, capacity,
                "\033[%u;1H\033[2K\033[1;37mAMOUNT\033[0m A %lu.%03lu g\r\n"
                "\033[%u;1H\033[2K%s\r\n\033[%u;1H",
                VIEW_ROW_AMOUNT,
                (unsigned long)(g->poured_mg[0] / 1000U), (unsigned long)(g->poured_mg[0] % 1000U),
                VIEW_ROW_PROGRESS, progress_line, VIEW_ROW_CURSOR);
        }
        return ((n < 0) || ((size_t)n >= capacity)) ? 0U : (size_t)n;
    }
    n = snprintf(detail, sizeof(detail), "SHAKE   [\033[1;32m%.*s\033[2;37m%.*s\033[0m] %u/4",
        (int)shake_level, shake_bars, (int)(4U - shake_level), shake_bars + shake_level,
        (unsigned int)shake_level);
    if ((n < 0) || ((size_t)n >= sizeof(detail))) { return 0U; }
    n = snprintf(buffer, capacity,
        "\033[%u;1H\033[2K%s\r\n"
        "\033[%u;1H\033[2KZONE    [\033[1;33m%s\033[0m]\r\n"
        "\033[%u;1H\033[2KPOINTER [\033[1;36m%s\033[0m]\r\n"
        "\033[%u;1H\033[2K%s\r\n"
        "\033[%u;1H\033[2KSKILLS  Checks %u (min %u) | Hits %u | Perfect %u | Cue %s\r\n"
        "\033[%u;1H",
        VIEW_ROW_PROGRESS, progress_line,
        VIEW_ROW_ZONE, zone,
        VIEW_ROW_POINTER, pointer,
        VIEW_ROW_SHAKE, detail,
        VIEW_ROW_SKILLS, (unsigned int)shown_checks, (unsigned int)shown_check_total,
        (unsigned int)shown_hits, (unsigned int)shown_perfects, g->cue_active ? "BEEP" : "-",
        VIEW_ROW_CURSOR);
    if ((n < 0) || ((size_t)n >= capacity)) { return 0U; }
    used = (size_t)n;
    return used;
}
