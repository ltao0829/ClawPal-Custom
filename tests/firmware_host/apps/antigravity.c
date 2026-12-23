/* Host checks for the Antigravity telemetry section (apps/agents/buddy_agents_telemetry.c). */

static bool antigravity_frame(const char *section, buddy_stats_t *out)
{
    static char frame[sizeof(telemetry_full) + 2048];
    snprintf(frame, sizeof(frame), "%.*s,\"antigravity\":%s}", (int)strlen(telemetry_full) - 1, telemetry_full, section);
    return telemetry(frame, out);
}

static void antigravity_checks(void)
{
    buddy_stats_t parsed;
    const char *valid =
        "{\"running\":true,\"available\":true,\"stale\":false,\"status\":\"local\",\"age_s\":5,"
        "\"working_count\":1,\"total_count\":2,\"items\":["
        "{\"title\":\"\xe4\xb8\xad\xe6\x96\x87\xe4\xbb\xbb\xe5\x8a\xa1\",\"project\":\"ClawPal\",\"state\":\"working\",\"age_s\":5},"
        "{\"title\":\"Review\",\"project\":\"Desktop\",\"state\":\"waiting\",\"age_s\":12}]}";
    check(antigravity_frame(valid, &parsed) && parsed.antigravity.present && parsed.antigravity.running &&
          parsed.antigravity.working_count == 1 && parsed.antigravity.total_count == 2 &&
          parsed.antigravity.item_count == 2 && !strcmp(parsed.antigravity.items[1].state, "waiting") &&
          !parsed.antigravity.usage.present,
          "antigravity: valid UTF-8 section with CJK title parses (omitted usage stays absent)");

    const char *with_usage =
        "{\"running\":true,\"available\":true,\"stale\":false,\"status\":\"local\",\"age_s\":5,"
        "\"working_count\":1,\"total_count\":2,\"items\":[],"
        "\"usage\":{\"available\":true,\"stale\":false,\"status\":\"live\",\"age_s\":12,\"groups\":["
        "{\"name\":\"Gemini Models\","
        "\"primary\":{\"available\":true,\"remaining_percent\":6.9,\"window_minutes\":300,\"reset_text\":\"Mon 21 Dec, 17:26\",\"resets_at\":1797845190},"
        "\"secondary\":{\"available\":true,\"remaining_percent\":85.0,\"window_minutes\":10080,\"reset_text\":\"Mon 28 Dec, 14:33\",\"resets_at\":1798439587}},"
        "{\"name\":\"Claude and GPT models\","
        "\"primary\":{\"available\":true,\"remaining_percent\":98.1,\"window_minutes\":300,\"reset_text\":\"Mon 21 Dec, 21:25\",\"resets_at\":1797859531},"
        "\"secondary\":{\"available\":true,\"remaining_percent\":99.0,\"window_minutes\":10080,\"reset_text\":\"Mon 28 Dec, 16:25\",\"resets_at\":1798446331}}]}}";
    check(antigravity_frame(with_usage, &parsed) && parsed.antigravity.usage.present &&
          parsed.antigravity.usage.available && !parsed.antigravity.usage.stale &&
          parsed.antigravity.usage.group_count == 2 &&
          !strcmp(parsed.antigravity.usage.groups[0].name, "Gemini Models") &&
          parsed.antigravity.usage.groups[0].primary.window_minutes == 300 &&
          parsed.antigravity.usage.groups[0].secondary.window_minutes == 10080 &&
          parsed.antigravity.usage.groups[0].primary.resets_at == 1797845190U &&
          !strcmp(parsed.antigravity.usage.groups[1].name, "Claude and GPT models"),
          "antigravity: valid 2-group usage section parses");

    check(antigravity_frame("{\"running\":true,\"available\":false,\"stale\":false,\"status\":\"waiting\",\"age_s\":0,\"working_count\":0,\"total_count\":0,\"items\":[],\"usage\":null}", &parsed) &&
          !parsed.antigravity.usage.present,
          "antigravity: null usage leaves usage.present false");

    check(!antigravity_frame("{\"running\":true,\"available\":false,\"stale\":false,\"status\":\"waiting\",\"age_s\":0,\"working_count\":0,\"total_count\":0,\"items\":[],\"usage\":{\"available\":false,\"stale\":false,\"status\":\"bogus\",\"age_s\":0,\"groups\":[]}}", NULL) &&
          !antigravity_frame("{\"running\":true,\"available\":false,\"stale\":false,\"status\":\"waiting\",\"age_s\":0,\"working_count\":0,\"total_count\":0,\"items\":[],\"usage\":{\"available\":true,\"stale\":false,\"status\":\"live\",\"age_s\":0,\"groups\":[{\"name\":\"a\",\"primary\":null,\"secondary\":null},{\"name\":\"b\",\"primary\":null,\"secondary\":null},{\"name\":\"c\",\"primary\":null,\"secondary\":null}]}}", NULL) &&
          !antigravity_frame("{\"running\":true,\"available\":false,\"stale\":false,\"status\":\"waiting\",\"age_s\":0,\"working_count\":0,\"total_count\":0,\"items\":[],\"usage\":{\"available\":true,\"stale\":false,\"status\":\"live\",\"age_s\":0,\"groups\":[{\"name\":\"a\",\"primary\":{\"available\":true,\"remaining_percent\":120,\"window_minutes\":300,\"reset_text\":\"\",\"resets_at\":0},\"secondary\":null}]}}", NULL),
          "antigravity: invalid usage status, >2 groups, or >100% is refused");
    check(telemetry(telemetry_full, &parsed) && !parsed.antigravity.present,
          "antigravity: missing section leaves present false");
    check(antigravity_frame("null", &parsed) && !parsed.antigravity.present,
          "antigravity: null section leaves present false");
    check(!antigravity_frame("[]", NULL) &&
          !antigravity_frame("{\"running\":true,\"available\":true,\"stale\":false,\"status\":\"bogus\",\"age_s\":0,\"working_count\":0,\"total_count\":0,\"items\":[]}", NULL) &&
          !antigravity_frame("{\"running\":true,\"available\":true,\"stale\":false,\"status\":\"idle\",\"age_s\":0,\"working_count\":0,\"total_count\":0,\"items\":[{\"title\":\"a\",\"project\":\"p\",\"state\":\"bad\",\"age_s\":0}]}", NULL),
          "antigravity: invalid status, state or shape is refused");
    check(!antigravity_frame("{\"running\":true,\"available\":true,\"stale\":false,\"status\":\"idle\",\"age_s\":0,\"working_count\":0,\"total_count\":4,\"items\":[{\"title\":\"a\",\"project\":\"p\",\"state\":\"recent\",\"age_s\":1},{\"title\":\"b\",\"project\":\"p\",\"state\":\"recent\",\"age_s\":1},{\"title\":\"c\",\"project\":\"p\",\"state\":\"recent\",\"age_s\":1},{\"title\":\"d\",\"project\":\"p\",\"state\":\"recent\",\"age_s\":1}]}", NULL),
          "antigravity: more than three items is refused");
    check(telemetry_edit("\"auto_open_apps\":false", "\"auto_open_apps\":true,\"auto_open\":{\"music\":false,\"codex\":false,\"claude\":false,\"antigravity\":true,\"gemini\":false}", &parsed) &&
          parsed.auto_open_antigravity && !parsed.auto_open_gemini,
          "antigravity: optional auto_open boolean parses");
    check(!telemetry_with("\"auto_open_apps\":false", "\"auto_open_apps\":true,\"auto_open\":{\"music\":false,\"codex\":false,\"claude\":false,\"antigravity\":1}"),
          "antigravity: non-boolean auto_open is refused");
}
