// Copyright (C) 2026 Sacrappy

// The performance overlay (F10, vk_menu.cpp), drawn with Dear ImGui over the window's image at the last step of a present.
// Modes: FPS (the rate, the frame time and the worst frame in a small box, top right) and Full (a panel with the machine's GPU,
// VRAM, CPU and RAM load and temperatures, the frame rate and frame times with a graph, the waits and the picture lines).
// Taken from the oot-pc port's runtime/ui/menu.cpp (the performance overlay, MIT, Copyright (c) 2026 Jeff Aigner and the
// totk-pc-recomp contributors, in the style of SavageWindRecomp's perf_overlay_draw, MIT, Copyright (c) 2026 Revivedx), with
// the catalog's English texts in place and the numbers from vk_perf.cpp. ImGui runs on the presentation thread only.
// (Sync 11: drawn inside the menu's Dear ImGui frame, upstream's vk_imgui.cpp, which records it into the window's image with the
// menu, sRGB and HDR handled there; this file keeps only its own font, style and drawing)
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "vk_internal.h"   // (first: it sets the Win32 platform before any Vulkan header)
#include "vk_menu.h"
#include "vk_framegen.h"  // (framegen_on, framegen_now: the Frame limit line)
#include "framegen_rows.h"  // (base_plan: the Base frame rate limit's line)
#include "vk_perf.h"
#include "perf_lows.h"   // (the 1% and 0.1% low lines)
#include "vk_fsr3.h"      // (fsr3_wanted: the Scaling line names the upscaler)
#include "vk_temporal.h"  // (temporal_mode)
#include "upscaler_rows.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace mkwvk {

HWND app_window();   // (vk_main.cpp)

namespace {

#include "overlay_font/roboto_ttf.inc"   // (Roboto Medium, Apache 2.0: overlay_font/LICENSE-Roboto.txt)

ImFont* roboto = nullptr;
bool style_ok = false;
ImGuiStyle base_style;

// The sizes are tuned for 1080 lines and follow the window's height. Under 720 lines at 100% display scale they stay at the
// 720 size; that floor grows with the window's DPI, so a small window on a 150% or 200% display still gets text as large as
// the display scale asks for.
unsigned window_dpi() {
    using Fn = UINT(WINAPI*)(HWND);
    static Fn get = (Fn)(void*)GetProcAddress(GetModuleHandleA("user32.dll"), "GetDpiForWindow");
    HWND w = app_window();
    return get && w ? get(w) : 96;
}
float overlay_scale(uint32_t h) {
    const float least = 720.0f * (float)window_dpi() / 96.0f;
    return ((float)h >= least ? (float)h : least) / 1080.0f;
}

// SavageWindRecomp's colours: dark green panels, gold accents.
void style_init(ImGuiStyle& s) {
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 14; s.FrameRounding = 8; s.GrabRounding = 8; s.TabRounding = 8; s.ChildRounding = 10;
    s.WindowPadding = ImVec2(28, 22); s.FramePadding = ImVec2(14, 8); s.ItemSpacing = ImVec2(14, 12);
    s.WindowBorderSize = 0; s.ScrollbarSize = 18;
    ImVec4* c = s.Colors;
    ImVec4 gold(0.93f, 0.76f, 0.33f, 1), green(0.15f, 0.36f, 0.25f, 1);
    c[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.09f, 0.08f, 0.94f);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_Text] = ImVec4(0.96f, 0.94f, 0.88f, 1);
    c[ImGuiCol_TextDisabled] = ImVec4(0.62f, 0.64f, 0.58f, 1);
    c[ImGuiCol_Button] = ImVec4(0.14f, 0.22f, 0.18f, 1);
    c[ImGuiCol_ButtonHovered] = green;
    c[ImGuiCol_ButtonActive] = ImVec4(0.21f, 0.50f, 0.34f, 1);
    c[ImGuiCol_Tab] = ImVec4(0.12f, 0.18f, 0.15f, 1);
    c[ImGuiCol_TabHovered] = green;
    c[ImGuiCol_TabSelected] = ImVec4(0.21f, 0.44f, 0.31f, 1);
    c[ImGuiCol_TabSelectedOverline] = gold;
    c[ImGuiCol_NavCursor] = gold;
    c[ImGuiCol_Separator] = ImVec4(0.30f, 0.36f, 0.30f, 1);
}

// Roboto Medium at 26 px per 1080 lines, in the menu's font atlas (Dear ImGui 1.92 bakes each size as it is asked for). Added
// before a frame begins (overlay_prepare), once the menu's context is there
void add_font() {
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;
    snprintf(fc.Name, sizeof fc.Name, "Roboto Medium (overlay)");
    roboto = ImGui::GetIO().Fonts->AddFontFromMemoryTTF((void*)roboto_ttf, (int)sizeof roboto_ttf, 26.0f, &fc);
    if (!roboto) logf("overlay: the font could not be added");
}

// ---- what the picture lines show: set by the present path
std::atomic<int> image_w{0}, image_h{0};

// ---- the FPS box: the rate over the presents of the last half second, the frame time and the worst frame of the window
uint64_t fps_last_ns, fps_win_ns, fps_max_ns;
int fps_frames;
char fps_text[96];

void fps_tick(uint64_t now) {
    const uint64_t d = now - fps_last_ns;
    if (!fps_last_ns || d > 2000000000ull) {   // first frame, or a stall the window should not average in
        fps_win_ns = fps_max_ns = 0;
        fps_frames = 0;
    } else {
        fps_win_ns += d;
        fps_frames++;
        if (d > fps_max_ns) fps_max_ns = d;
        if (fps_win_ns >= 500000000ull) {
            snprintf(fps_text, sizeof fps_text, "%.0f fps  %.1f ms  max %.1f ms", fps_frames * 1e9 / fps_win_ns,
                     fps_win_ns / 1e6 / fps_frames, fps_max_ns / 1e6);
            fps_win_ns = fps_max_ns = 0;
            fps_frames = 0;
        }
    }
    fps_last_ns = now;
}

// The panel keeps its width while the numbers change: every column is as wide as the widest text it can show, measured on
// samples of 8s (Roboto's digits share one width), and the numbers are right-aligned in it.
struct PerfCol { const char* fmt; float sample; };

const char* kNone = "-";

float perf_text_w(const char* fmt, float v) {
    char b[64];
    snprintf(b, sizeof b, fmt, v);
    return ImGui::CalcTextSize(b).x;
}

// A fixed column as wide as the widest of the formats (with their samples) and labels given.
void perf_column(const char* id, const PerfCol* cols, int n, const char* const* labels = nullptr, int nl = 0) {
    float w = ImGui::CalcTextSize(kNone).x;
    for (int i = 0; i < n; i++) w = fmaxf(w, perf_text_w(cols[i].fmt, cols[i].sample));
    for (int i = 0; i < nl; i++) w = fmaxf(w, ImGui::CalcTextSize(labels[i]).x);
    ImGui::TableSetupColumn(id, ImGuiTableColumnFlags_WidthFixed, w);
}

void perf_right(const char* s, bool dim) {
    const float pad = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(s).x;
    if (pad > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad);
    if (dim) ImGui::TextDisabled("%s", s);
    else ImGui::TextUnformatted(s);
}

// One cell of the full panel's table: fmt (one number) with v, or "-" when the machine gives none.
void perf_cell(const char* fmt, float v) {
    ImGui::TableNextColumn();
    if (v < 0) return perf_right(kNone, true);
    char b[64];
    snprintf(b, sizeof b, fmt, v);
    perf_right(b, false);
}

void perf_label(const char* label, const ImVec4& c) {
    ImGui::TableNextColumn();
    ImGui::TextColored(c, "%s", label);
}

float perf_gb(float mb) { return mb < 0 ? -1 : mb / 1024; }

const char* kFmtPct = "%.0f%%";
const char* kFmtTemp = "%.0f \xC2\xB0""C";
const char* kFmtPower = "%.0f W";
const char* kFmtMhz = "%.0f MHz";
const char* kFmtGb = "%.1f GB";
const char* kFmtGbOf = "/ %.1f GB";
const char* kFmtGamePct = "game %.0f%%";
const char* kFmtGameGb = "game %.1f GB";
const char* kFmtFps = "%.0f FPS";
const char* kFmtFrameMs = "%.1f ms";
const char* kFmtMaxMs = "max %.1f ms";
const char* kFmtMs = "%.2f ms";
const char* kFmtPerFrame = "%.1f per frame";

// The picture lines: the window, the game image the present shows, how the present scales it, the frame limit and the
// presentation mode in use.
void perf_picture(uint32_t w, uint32_t h, const ImVec4& c) {
    char v[6][64];
    snprintf(v[0], sizeof v[0], "%ux%u", w, h);
    if (image_w.load() > 0) snprintf(v[1], sizeof v[1], "%ux%u", (unsigned)image_w.load(), (unsigned)image_h.load());
    else snprintf(v[1], sizeof v[1], "%s", kNone);
    // (HeyListen) the 3D scene's size: the Resolution row's fixed scale of the game image (a twelfth, as vk_menu.cpp's game_size), or
    // the game's own dynamic resolution
    if (resolution_auto() || image_w.load() <= 0) {
        snprintf(v[2], sizeof v[2], "%s", resolution_auto() ? "auto (dynamic)" : kNone);
    } else {
        const int s = resolution_scale();   // (1/10000)
        const unsigned iw = (unsigned)image_w.load(), ih = (unsigned)image_h.load();
        snprintf(v[2], sizeof v[2], "%ux%u (%d%%)", (unsigned)((iw * (uint64_t)s + 9999) / 10000), (unsigned)(ih * (uint64_t)s / 10000),
                 (s + 50) / 100);
    }
    // (the present's filter, game image to window; an upscaler that makes the game image from the 3D scene named before it:
    // the row said "bilinear" alone while DLSS drew)
    static const char* const scaling[] = {"bilinear", "Catmull-Rom", "Lanczos"};
    static const char* const engines[] = {"", "DLSS", "DLAA", "FSR 3.1", "FSR 4", "FSR 4 AA", "", "XeSS", "XeSS AA"};
    const int mode = temporal_mode();
    const char* engine = upscaler_off() ? "no upscaler" : fsr3_wanted() ? "FSR 3.1" : (mode > 0 && mode < upscaler_rows::kUpscalers ? engines[mode] : "");
    snprintf(v[3], sizeof v[3], "%s%s%s", engine, *engine ? " + " : "", scaling[opts.upscale < 0 || opts.upscale > 2 ? 0 : opts.upscale]);
    {   // (HeyListen) the frame rate limit (what host/nn_vi.c paces at): the rate shown, the game's frames and the made ones. With a
        // fixed frame generation multiplier the game runs at the limit over it. The VRR row holds a limit above 60 under the refresh
        int limit = menu_fps_limit();
        if (const int cap = vrr_fps_cap(); limit > 60 && cap >= 60 && cap < limit) limit = cap;   // (the VRR row: held under the refresh)
        const int mult = framegen_on() && framegen_now() >= 2 ? framegen_now() : 1;
        if (const int base = menu_base_fps(); base > 0) {   // (the Base frame rate limit: the game's own rate, the shown one its multiple)
            double game = 0;
            const int shown = framegen_rows::base_plan(base, mult, vrr_fps_cap(), &game);
            if (mult > 1) snprintf(v[4], sizeof v[4], "%d fps (game %d x %d)", shown, (int)(game + 0.5), mult);
            else if (opts.framegen == 1) snprintf(v[4], sizeof v[4], "game %d fps, Auto frame generation", shown);
            else snprintf(v[4], sizeof v[4], "%d fps", shown);
        } else
        if (limit == 0 && mult > 1) snprintf(v[4], sizeof v[4], "Unlimited, %dx frame generation", mult);
        else if (limit == 0) snprintf(v[4], sizeof v[4], "Unlimited");
        else if (limit < 0) snprintf(v[4], sizeof v[4], "%s", opts.framegen >= 1 ? "60 fps + frame generation" : "60 fps");
        else if (mult > 1) snprintf(v[4], sizeof v[4], "%d fps (game %d x %d)", limit, limit / mult, mult);
        else if (opts.framegen == 1) snprintf(v[4], sizeof v[4], "%d fps, Auto frame generation", limit);
        else snprintf(v[4], sizeof v[4], "%d fps", limit);
    }
    snprintf(v[5], sizeof v[5], "%s", dev.present_mode_name ? dev.present_mode_name : kNone);
    static const char* const labels[6] = {"Window", "Game image", "3D scene", "Scaling", "Frame limit", "Presentation"};
    if (!ImGui::BeginTable("##perfp", 2, ImGuiTableFlags_SizingFixedFit)) return;
    float vw = 0;
    for (auto& s : v) vw = fmaxf(vw, ImGui::CalcTextSize(s).x);
    ImGui::TableSetupColumn("##p0", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("##p1", ImGuiTableColumnFlags_WidthFixed, vw);
    for (int i = 0; i < 6; i++) {
        perf_label(labels[i], c);
        ImGui::TableNextColumn();
        perf_right(v[i], false);
    }
    ImGui::EndTable();
}

// (HeyListen) The 1% low and 0.1% low lines under the graph: the 99th and 99.9th percentile's frame over the last 30 s or 1000 frames (perf_lows.h),
// worked out twice a second, never while the overlay is hidden or compact. With frame generation they count the frames shown
void perf_lows_draw(const ImVec4& c) {
    static uint64_t at;
    static char v[2][24], l1[40], l01[40];
    const uint64_t now = (uint64_t)prof_now();
    if (!at || now - at >= 500000000ull) {
        at = now;
        double a = 0, b = 0;
        int n = 0;
        perf_lows(&a, &b, &n);
        perflows::text(v[0], sizeof v[0], a, n);
        perflows::text(v[1], sizeof v[1], b, n);
        const bool fg = framegen_on() && framegen_now() >= 2;
        snprintf(l1, sizeof l1, "%s", fg ? "1% low (shown frames)" : "1% low");
        snprintf(l01, sizeof l01, "%s", fg ? "0.1% low (shown frames)" : "0.1% low");
    }
    if (!ImGui::BeginTable("##perfl", 2, ImGuiTableFlags_SizingFixedFit)) return;
    ImGui::TableSetupColumn("##l0", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("##l1", ImGuiTableColumnFlags_WidthFixed, perf_text_w("%.0f FPS", 888));
    perf_label(l1, c);
    ImGui::TableNextColumn();
    perf_right(v[0], v[0][0] == '-');
    perf_label(l01, c);
    ImGui::TableNextColumn();
    perf_right(v[1], v[1][0] == '-');
    ImGui::EndTable();
}

// the waits of the render thread, per frame, averaged over the last half second; -1 reads "-" (the counters are not kept here)
PerfWaits waits_now() {
    PerfWaits w;
    perf_waits(&w);
    return w;
}

void perf_full_draw(uint32_t width, uint32_t height, float scale, bool menu_open) {
    const float w = (float)width;
    PerfStats s;
    perf_snapshot(&s);
    ImGui::SetNextWindowPos(ImVec2(w - 12 * scale, 12 * scale), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowBgAlpha(0.6f);
    ImGui::Begin("##perf", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    if (menu_open) ImGui::BringWindowToDisplayBack(ImGui::GetCurrentWindow());
    else ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImGui::SetWindowFontScale(0.72f);
    const ImVec4 gpu_c(0.55f, 0.83f, 0.31f, 1), cpu_c(0.18f, 0.59f, 0.80f, 1), ram_c(0.80f, 0.45f, 0.70f, 1),
        fps_c(0.95f, 0.95f, 0.95f, 1), wait_c(0.93f, 0.76f, 0.33f, 1), pic_c(0.62f, 0.70f, 0.95f, 1);
    if (ImGui::BeginTable("##perft", 4, ImGuiTableFlags_SizingFixedFit)) {
        static const char* const labels[] = {"GPU", "VRAM", "CPU", "RAM"};
        static const PerfCol c0[] = {{kFmtFps, 888}};
        static const PerfCol c1[] = {{kFmtPct, 100}, {kFmtGb, 888.8f}, {kFmtFrameMs, 888.8f}};
        static const PerfCol c2[] = {{kFmtTemp, 188}, {kFmtGbOf, 888.8f}, {kFmtMaxMs, 8888.8f}};
        static const PerfCol c3[] = {{kFmtPower, 888}, {kFmtMhz, 8888}, {kFmtGamePct, 100}, {kFmtGameGb, 888.8f}};
        perf_column("##c0", c0, 1, labels, 4);
        perf_column("##c1", c1, 3);
        perf_column("##c2", c2, 3);
        perf_column("##c3", c3, 4);
        perf_label("GPU", gpu_c);
        perf_cell(kFmtPct, s.gpu_pct);
        perf_cell(kFmtTemp, s.gpu_temp_c);
        perf_cell(kFmtPower, s.gpu_power_w);
        perf_label("VRAM", gpu_c);
        perf_cell(kFmtGb, perf_gb(s.vram_used_mb));
        perf_cell(kFmtGbOf, perf_gb(s.vram_total_mb));
        perf_cell(kFmtMhz, s.gpu_clock_mhz);
        perf_label("CPU", cpu_c);
        perf_cell(kFmtPct, s.cpu_total_pct);
        perf_cell(kFmtTemp, s.cpu_temp_c);
        perf_cell(kFmtGamePct, s.cpu_game_pct);
        perf_label("RAM", ram_c);
        perf_cell(kFmtGb, perf_gb(s.ram_used_mb));
        perf_cell(kFmtGbOf, perf_gb(s.ram_total_mb));
        perf_cell(kFmtGameGb, perf_gb(s.ram_game_mb));
        ImGui::TableNextColumn();   // the frame row: no label, the rate in its place
        char b[64];
        snprintf(b, sizeof b, kFmtFps, s.fps);
        ImGui::TextColored(fps_c, "%s", b);
        perf_cell(kFmtFrameMs, s.frame_ms_avg);
        perf_cell(kFmtMaxMs, s.frame_ms_max);
        ImGui::EndTable();
    }
    const float top = s.frame_ms_max > 50 ? s.frame_ms_max : 50;
    // as wide as the panel the tables size; the plot does not count toward that width, so the panel can still shrink
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    const float max_x = win->DC.CursorMaxPos.x;
    ImGui::PlotLines("##ft", s.frame_ms, kPerfHistory, 0, nullptr, 0, top, ImVec2(-FLT_MIN, 48 * scale));
    win->DC.CursorMaxPos.x = max_x;
    perf_lows_draw(fps_c);
    // per frame, averaged over the last half second; the labels' column stretches, so the numbers end at the panel's right
    // edge, and the table still asks for no more than its widest label and number
    if (ImGui::BeginTable("##perfw", 2, ImGuiTableFlags_SizingFixedFit)) {
        static const PerfCol c1[] = {{kFmtMs, 888.88f}, {kFmtPerFrame, 888.8f}};
        const PerfWaits wt = waits_now();
        ImGui::TableSetupColumn("##w0", ImGuiTableColumnFlags_WidthStretch);
        perf_column("##w1", c1, 2);
        perf_label("GPU frame prep", wait_c);
        perf_cell(kFmtMs, wt.replay_ms);
        perf_label("GPU busy per frame", wait_c);
        perf_cell(kFmtMs, wt.gpu_ms);
        perf_label("Pipeline waits", wait_c);
        perf_cell(kFmtMs, wt.pipe_wait_ms);
        perf_label("Shader waits", wait_c);
        perf_cell(kFmtMs, wt.shader_wait_ms);
        perf_label("Texture uploads", wait_c);
        perf_cell(kFmtPerFrame, wt.tex_uploads);
        ImGui::EndTable();
    }
    perf_picture(width, height, pic_c);
    if (s.gpu_name[0]) ImGui::TextDisabled("%s", s.gpu_name);
    if (s.cpu_name[0]) ImGui::TextDisabled("%s", s.cpu_name);
    ImGui::End();
}

void perf_fps_draw(uint32_t width, float scale, bool menu_open) {
    if (!fps_text[0]) return;
    // with the menu open: under its window, else over everything
    ImDrawList* dl = menu_open ? ImGui::GetBackgroundDrawList() : ImGui::GetForegroundDrawList();
    const ImVec2 sz = ImGui::CalcTextSize(fps_text);
    const float pad = 6 * scale;
    const ImVec2 p((float)width - 12 * scale - sz.x - pad * 2, 12 * scale);   // the top right corner: the game's HUD leaves it empty
    dl->AddRectFilled(p, ImVec2(p.x + sz.x + pad * 2, p.y + sz.y + pad * 2), IM_COL32(0, 0, 0, 150), 4 * scale);
    dl->AddText(ImVec2(p.x + pad, p.y + pad), IM_COL32(255, 255, 255, 235), fps_text);
}

} // namespace

void overlay_note_image(int w, int h) { image_w = w, image_h = h; }

void overlay_prepare() {
    if (!roboto && ImGui::GetCurrentContext()) add_font();
}

void overlay_draw(uint32_t w, uint32_t h, int mode, bool menu_open) {
    if (mode < 1 || !w || !h || !roboto || !ImGui::GetCurrentContext()) return;
    if (!style_ok) style_init(base_style), style_ok = true;
    const float scale = overlay_scale(h);
    // (the overlay's style and font for its own drawing; the menu's back after it)
    ImGuiStyle& st = ImGui::GetStyle();
    const ImGuiStyle saved = st;
    st = base_style;
    st.ScaleAllSizes(scale);
    ImGui::PushFont(roboto, 26.0f * scale);
    if (mode == 1) fps_tick((uint64_t)prof_now());
    if (mode == 2) perf_full_draw(w, h, scale, menu_open);
    else perf_fps_draw(w, scale, menu_open);
    ImGui::PopFont();
    st = saved;
}


} // namespace mkwvk
