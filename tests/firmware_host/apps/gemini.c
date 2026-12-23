/* Host checks for the Gemini telemetry section (apps/agents/buddy_agents_telemetry.c). */

static bool gemini_frame(const char *section, buddy_stats_t *out)
{
    static char frame[sizeof(telemetry_full) + 1024];
    snprintf(frame, sizeof(frame), "%.*s,\"gemini\":%s}", (int)strlen(telemetry_full) - 1, telemetry_full, section);
    return telemetry(frame, out);
}

static void gemini_checks(void)
{
    buddy_stats_t parsed;
    check(gemini_frame("{\"running\":true,\"available\":false,\"stale\":false,\"status\":\"desktop\",\"age_s\":0,\"working_count\":0,\"total_count\":0,\"items\":[]}", &parsed) &&
          parsed.gemini.present && parsed.gemini.running && !strcmp(parsed.gemini.status, "desktop"),
          "gemini: desktop status parses cleanly");
    check(telemetry(telemetry_full, &parsed) && !parsed.gemini.present,
          "gemini: missing section leaves present false");
    check(gemini_frame("null", &parsed) && !parsed.gemini.present,
          "gemini: null section leaves present false");
    check(!gemini_frame("{\"running\":true,\"available\":true,\"stale\":false,\"status\":\"local\",\"age_s\":0,\"working_count\":0,\"total_count\":1,\"items\":[{\"title\":\"0123456789012345678901234567890123456789012345678901234567890123\",\"project\":\"p\",\"state\":\"working\",\"age_s\":0}]}", NULL),
          "gemini: 64-byte title is refused");
    check(!gemini_frame("{\"running\":true,\"available\":true,\"stale\":false,\"status\":\"local\",\"age_s\":0,\"working_count\":0,\"total_count\":1,\"items\":[{\"title\":\"bad\\ttitle\",\"project\":\"p\",\"state\":\"working\",\"age_s\":0}]}", NULL),
          "gemini: control characters in title are refused");
    check(telemetry_edit("\"auto_open_apps\":false", "\"auto_open_apps\":true,\"auto_open\":{\"music\":false,\"codex\":false,\"claude\":false,\"antigravity\":false,\"gemini\":true}", &parsed) &&
          !parsed.auto_open_antigravity && parsed.auto_open_gemini,
          "gemini: optional auto_open boolean parses");
}
