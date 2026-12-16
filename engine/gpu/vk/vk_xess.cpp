// (HeyListen, Claude 15/12) Intel XeSS-SR, one of the temporal upscaler's engines (vk_temporal.h; vk_xess.h). The frame
// chain it draws with is vk_temporal.cpp's, as FSR 4's and DLSS's: the colour as the game's network samples it (LDR,
// perceptual), the depth (not reversed), the motion in render pixels towards the frame before, and the camera jitter. It
// follows the XeSS SDK's Vulkan API (third_party/xess/xess_vk.h, MIT): the inputs in SHADER_READ_ONLY_OPTIMAL, the output in
// GENERAL, recorded into the chain's command buffer. First written for Lichii (lichii-arc vk_xess_upscaler.cpp /
// xess_runtime.cpp), GPL-3.0-or-later.
//
// The Upscaler row's Intel XeSS (upscaler_rows.h XESS: a slot of its own on the chain, vk_temporal.cpp engine_of). Intel's libxess.dll is looked for in
// RX_VK_XESS_DIR, the executable's folder, then the game folder. RX_VK_XESS_JITTER_SCALE / RX_VK_XESS_VELOCITY_SCALE="x,y":
// the signs of the jitter and the motion as XeSS reads them (default 1,1). RX_VK_XESS_QUALITY=100..106: a fixed quality
// setting instead of the one whose input range holds the render size.
#include "vk_xess.h"

#ifdef _WIN32   // (Intel ships libxess.dll for Windows only: elsewhere the stubs at the end say XeSS is not here)
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>

#include "vk_paths.h"
#include "vk_temporal.h"
#include "vk_texture.h"

#include "../../third_party/xess/xess_vk.h"

#include "vk_work.h"   // (after the others: the barriers here count as work for full_barrier)

namespace mkwvk {

namespace {

int env_int(const char* name, int unset) {
    const char* e = getenv(name);
    return e && *e ? atoi(e) : unset;
}

void env_pair(const char* name, float out[2]) {
    out[0] = out[1] = 1.0f;
    if (const char* e = getenv(name); e && *e) {
        char* end = nullptr;
        out[0] = strtof(e, &end);
        out[1] = end && *end == ',' ? strtof(end + 1, nullptr) : out[0];
    }
}

/// Intel's library, loaded once
struct Library {
    std::mutex mu;
    bool tried = false, ok = false;
    bool device_ready = false;   // (the device was made with XeSS's extensions and features)
    HMODULE lib = nullptr;
    char version[32] = "?";
    decltype(&xessGetVersion) get_version = nullptr;
    decltype(&xessVKGetRequiredInstanceExtensions) instance_extensions = nullptr;
    decltype(&xessVKGetRequiredDeviceExtensions) device_extensions = nullptr;
    decltype(&xessVKGetRequiredDeviceFeatures) device_features = nullptr;
    decltype(&xessVKCreateContext) create = nullptr;
    decltype(&xessVKInit) init = nullptr;
    decltype(&xessVKExecute) execute = nullptr;
    decltype(&xessDestroyContext) destroy = nullptr;
    decltype(&xessSetLoggingCallback) set_logging = nullptr;
    decltype(&xessIsOptimalDriver) optimal_driver = nullptr;
    decltype(&xessSetJitterScale) set_jitter_scale = nullptr;
    decltype(&xessSetVelocityScale) set_velocity_scale = nullptr;
    decltype(&xessGetOptimalInputResolution) input_range = nullptr;
    decltype(&xessGetIntelXeFXVersion) xefx_version = nullptr;
    VkPipelineCache cache = VK_NULL_HANDLE;   // (XeSS's pipelines, kept for the next context's xessVKInit)
};
// (never destroyed: Hookshot leaves through ExitProcess with the device alive, as vk_fsr4.cpp's lib())
Library& lib() {
    static Library& l = *new Library;
    return l;
}

std::vector<std::string> library_dirs() {
    std::vector<std::string> d;
    if (const char* e = getenv("RX_VK_XESS_DIR"); e && *e) d.emplace_back(e);
    char exe[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, exe, MAX_PATH);
    if (n && n < MAX_PATH) {
        std::string s(exe, n);
        d.push_back(s.substr(0, s.find_last_of("\\/")));
    }
    n = game_module_path(exe, MAX_PATH);
    if (n && n < MAX_PATH) {
        std::string s(exe, n);
        s = s.substr(0, s.find_last_of("\\/"));
        if (d.empty() || d.back() != s) d.push_back(s);
    }
    return d;
}

template <class F>
bool get(F& f, const char* name) {
    f = (F)(void*)GetProcAddress(lib().lib, name);
    if (!f) logf("vk: XeSS: libxess.dll lacks %s", name);
    return f != nullptr;
}

bool load() {
    Library& l = lib();
    std::lock_guard lk(l.mu);
    if (l.tried) return l.ok;
    l.tried = true;
    std::string where;
    for (const std::string& dir : library_dirs()) {
        where += (where.empty() ? "" : ", ") + dir;
        const std::string path = dir + "\\libxess.dll";
        if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        l.lib = LoadLibraryExA(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!l.lib) {
            logf("vk: XeSS: %s not loaded (Windows error %lu)", path.c_str(), (unsigned long)GetLastError());
            continue;
        }
        logf("vk: XeSS: %s", path.c_str());
        break;
    }
    if (!l.lib) {
        logf("vk: XeSS: no libxess.dll in %s", where.c_str());
        return false;
    }
    bool all = get(l.get_version, "xessGetVersion");
    all &= get(l.instance_extensions, "xessVKGetRequiredInstanceExtensions");
    all &= get(l.device_extensions, "xessVKGetRequiredDeviceExtensions");
    all &= get(l.device_features, "xessVKGetRequiredDeviceFeatures");
    all &= get(l.create, "xessVKCreateContext");
    all &= get(l.init, "xessVKInit");
    all &= get(l.execute, "xessVKExecute");
    all &= get(l.destroy, "xessDestroyContext");
    all &= get(l.set_logging, "xessSetLoggingCallback");
    all &= get(l.optimal_driver, "xessIsOptimalDriver");
    all &= get(l.set_jitter_scale, "xessSetJitterScale");
    all &= get(l.set_velocity_scale, "xessSetVelocityScale");
    all &= get(l.input_range, "xessGetOptimalInputResolution");
    get(l.xefx_version, "xessGetIntelXeFXVersion");   // (optional: says whether the XMX path runs)
    if (!all) return false;
    xess_version_t v{};
    if (l.get_version(&v) == XESS_RESULT_SUCCESS) snprintf(l.version, sizeof l.version, "%u.%u.%u", v.major, v.minor, v.patch);
    l.ok = true;
    return true;
}

void on_message(const char* message, xess_logging_level_t level) {
    logf("vk: XeSS: Intel's %s: %s", level >= XESS_LOGGING_LEVEL_ERROR ? "error" : "warning", message ? message : "");
}

/// A context made and initialized for one output size and quality: the render size may move within [min, max]
struct Context {
    xess_context_handle_t context = nullptr;
    uint32_t width = 0, height = 0;
    xess_quality_settings_t quality = XESS_QUALITY_SETTING_ULTRA_QUALITY;
    xess_2d_t min{}, max{};
    ~Context() {
        if (context) lib().destroy(context);
    }
};

struct State {
    std::shared_ptr<Context> context;
    uint32_t in_w = 0, in_h = 0;
    uint64_t evals = 0;
    int told_resets = 0;
    bool reset_next = false;   // (a new context: no history)
};
State& st() {
    static State& s = *new State;
    return s;
}

const char* quality_name(xess_quality_settings_t q) {
    switch (q) {
    case XESS_QUALITY_SETTING_ULTRA_PERFORMANCE: return "Ultra Performance";
    case XESS_QUALITY_SETTING_PERFORMANCE: return "Performance";
    case XESS_QUALITY_SETTING_BALANCED: return "Balanced";
    case XESS_QUALITY_SETTING_QUALITY: return "Quality";
    case XESS_QUALITY_SETTING_ULTRA_QUALITY: return "Ultra Quality";
    case XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS: return "Ultra Quality Plus";
    case XESS_QUALITY_SETTING_AA: return "Native AA";
    default: return "?";
    }
}

bool holds(const xess_2d_t& min, const xess_2d_t& max, uint32_t w, uint32_t h) {
    return w >= min.x && w <= max.x && h >= min.y && h <= max.y;
}

/// A context for outputs of ow x oh whose input range holds rw x rh (XeSS's own scale factors), or nullptr
std::shared_ptr<Context> make_context(uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh) {
    Library& l = lib();
    auto c = std::make_shared<Context>();
    const auto t0 = std::chrono::steady_clock::now();
    if (l.create(dev.instance, dev.physical, dev.device, &c->context) != XESS_RESULT_SUCCESS || !c->context) {
        logf("vk: XeSS: xessVKCreateContext failed");
        c->context = nullptr;
        return nullptr;
    }
    l.set_logging(c->context, XESS_LOGGING_LEVEL_WARNING, &on_message);
    const xess_2d_t out{ow, oh};
    static const int fixed = env_int("RX_VK_XESS_QUALITY", 0);
    const xess_quality_settings_t order[] = {XESS_QUALITY_SETTING_AA, XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS,
                                             XESS_QUALITY_SETTING_ULTRA_QUALITY, XESS_QUALITY_SETTING_QUALITY,
                                             XESS_QUALITY_SETTING_BALANCED, XESS_QUALITY_SETTING_PERFORMANCE,
                                             XESS_QUALITY_SETTING_ULTRA_PERFORMANCE};
    bool found = false;
    float best_gap = 1e9f;
    for (xess_quality_settings_t q : order) {
        if (fixed && q != (xess_quality_settings_t)fixed) continue;
        xess_2d_t opt{}, mn{}, mx{};
        if (l.input_range(c->context, &out, q, &opt, &mn, &mx) != XESS_RESULT_SUCCESS) continue;
        if (holds(mn, mx, rw, rh) || fixed) {
            c->quality = q, c->min = mn, c->max = mx, found = true;
            break;
        }
        // (none holds it: the nearest optimal size)
        const float gap = fabsf((float)opt.x - (float)rw);
        if (gap < best_gap) best_gap = gap, c->quality = q, c->min = mn, c->max = mx;
    }
    if (!found)
        logf("vk: XeSS: no quality takes %ux%u into %ux%u; %s (input %ux%u..%ux%u)", rw, rh, ow, oh, quality_name(c->quality),
             c->min.x, c->min.y, c->max.x, c->max.y);
    if (!l.cache) {
        VkPipelineCacheCreateInfo pc{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
        if (vkCreatePipelineCache(dev.device, &pc, nullptr, &l.cache) != VK_SUCCESS) l.cache = VK_NULL_HANDLE;
    }
    xess_vk_init_params_t p{};
    p.outputResolution = out;
    p.qualitySetting = c->quality;
    p.initFlags = XESS_INIT_FLAG_LDR_INPUT_COLOR;   // (tonemapped colour, standard depth, render-size motion in pixels)
    p.creationNodeMask = 1, p.visibleNodeMask = 1;
    p.pipelineCache = l.cache;
    const xess_result_t r = l.init(c->context, &p);
    if (r != XESS_RESULT_SUCCESS) {
        logf("vk: XeSS: xessVKInit %ux%u (%s) failed (%d)", ow, oh, quality_name(c->quality), (int)r);
        return nullptr;
    }
    float js[2], vs[2];
    env_pair("RX_VK_XESS_JITTER_SCALE", js);
    env_pair("RX_VK_XESS_VELOCITY_SCALE", vs);
    l.set_jitter_scale(c->context, js[0], js[1]);
    l.set_velocity_scale(c->context, vs[0], vs[1]);
    c->width = ow, c->height = oh;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    xess_version_t xefx{};
    const bool xmx = l.xefx_version && l.xefx_version(c->context, &xefx) == XESS_RESULT_SUCCESS;
    logf("vk: XeSS %s: made for %ux%u, %s (input %ux%u..%ux%u), %s, %.0f ms (frame %llu; jitter scale %g,%g, motion %g,%g)%s",
         l.version, ow, oh, quality_name(c->quality), c->min.x, c->min.y, c->max.x, c->max.y, xmx ? "XMX path" : "DP4a path", ms,
         (unsigned long long)texture_frame_no(), js[0], js[1], vs[0], vs[1],
         l.optimal_driver(c->context) == XESS_RESULT_SUCCESS ? "" : "; the driver is older than XeSS recommends");
    return c;
}

xess_vk_image_view_info view(const TemporalImage& im, uint32_t w, uint32_t h) {
    xess_vk_image_view_info v{};
    v.imageView = im.view;
    v.image = im.image;
    v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    v.format = im.format;
    v.width = w;
    v.height = h;
    return v;
}

VkImageMemoryBarrier2 barrier(VkImage image, VkAccessFlags2 src, VkAccessFlags2 dst, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.srcAccessMask = src, b.dstAccessMask = dst, b.oldLayout = from, b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image, b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return b;
}
void barriers(VkCommandBuffer cmd, const VkImageMemoryBarrier2* b, uint32_t n) {
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = n, di.pImageMemoryBarriers = b;
    vkCmdPipelineBarrier2(cmd, &di);
}

// ---- the engine (vk_temporal.h TemporalEngine) ----

bool start() {
    if (!xess_active()) {
        logf("vk: XeSS: cannot run here (%s)", lib().ok ? "the device was made without its extensions" : "no library");
        return false;
    }
    return true;
}

void release() {
    State& s = st();
    if (!s.context) return;
    std::shared_ptr<Context> old = std::move(s.context);
    temporal_later([old] {});   // (destroyed a few frames on: recorded work may still use it)
    s.context.reset();
}

int prepare(VkCommandBuffer, uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh, uint32_t* in_w, uint32_t* in_h, const char** why) {
    State& s = st();
    int made = 1;
    if (!s.context || s.context->width != ow || s.context->height != oh || !holds(s.context->min, s.context->max, rw, rh)) {
        if (s.context) logf("vk: XeSS: made again for %ux%u -> %ux%u", rw, rh, ow, oh);
        release();
        s.context = make_context(rw, rh, ow, oh);
        if (!s.context) return *why = "XeSS was not made", -1;
        s.in_w = s.in_h = 0;
        s.reset_next = true;
        made = 2;
    }
    s.in_w = std::min(std::max(s.in_w, rw), ow), s.in_h = std::min(std::max(s.in_h, rh), oh);
    *in_w = s.in_w, *in_h = s.in_h;
    return made;
}

bool evaluate(VkCommandBuffer cmd, const TemporalFrame& f) {
    State& s = st();
    Library& l = lib();
    constexpr VkImageLayout G = VK_IMAGE_LAYOUT_GENERAL, R = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr VkAccessFlags2 any = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    const VkImageMemoryBarrier2 in[4] = {barrier(f.color.image, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_ACCESS_2_SHADER_READ_BIT, G, R),
                                         barrier(f.depth.image, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_ACCESS_2_SHADER_READ_BIT, G, R),
                                         barrier(f.motion.image, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_ACCESS_2_SHADER_READ_BIT, G, R),
                                         barrier(f.output.image, any, any, G, G)};
    barriers(cmd, in, 4);

    xess_vk_execute_params_t p{};
    p.colorTexture = view(f.color, f.color.width, f.color.height);
    p.velocityTexture = view(f.motion, f.motion.width, f.motion.height);
    p.depthTexture = view(f.depth, f.depth.width, f.depth.height);
    p.outputTexture = view(f.output, f.output.width, f.output.height);
    p.jitterOffsetX = f.jitter[0];   // (render pixels, as the projection was offset: the same as DLSS's and FSR's)
    p.jitterOffsetY = f.jitter[1];
    p.exposureScale = 1.0f;
    p.resetHistory = (f.reset || s.reset_next) ? 1 : 0;
    p.inputWidth = f.render_w;
    p.inputHeight = f.render_h;
    const xess_result_t r = l.execute(s.context->context, cmd, &p);
    note_work();
    s.reset_next = false;

    const VkImageMemoryBarrier2 out[4] = {barrier(f.color.image, VK_ACCESS_2_SHADER_READ_BIT, any, R, G),
                                          barrier(f.depth.image, VK_ACCESS_2_SHADER_READ_BIT, any, R, G),
                                          barrier(f.motion.image, VK_ACCESS_2_SHADER_READ_BIT, any, R, G),
                                          barrier(f.output.image, any, any, G, G)};
    barriers(cmd, out, 4);
    if (r != XESS_RESULT_SUCCESS) {
        logf("vk: XeSS: xessVKExecute failed (%d)", (int)r);
        return false;
    }
    if (s.evals++ == 0 || (f.reset && s.told_resets < 40))
        s.told_resets++, logf("vk: XeSS: %ux%u -> %ux%u, jitter %+.3f %+.3f px%s", f.render_w, f.render_h, f.output.width,
                              f.output.height, f.jitter[0], f.jitter[1], f.reset ? " (history reset)" : "");
    return true;
}

uint64_t memory() { return 0; }

const TemporalEngine kEngine{"Intel XeSS", "XeSS", start, prepare, evaluate, release, memory, nullptr};

}  // namespace

bool xess_requested() {   // (16/12: on unless RX_VK_XESS=0; it then runs only where the Upscaler row chooses it)
    static const bool asked = env_int("RX_VK_XESS", 1) != 0;
    return asked;
}

bool xess_active() { return xess_requested() && lib().ok && lib().device_ready; }

void xess_device_extensions(std::vector<const char*>& want, const std::vector<VkExtensionProperties>& all) {
    if (!xess_requested() || !load()) return;
    Library& l = lib();
    uint32_t ni = 0, min_api = 0;
    const char* const* inames = nullptr;
    if (l.instance_extensions(&ni, &inames, &min_api) == XESS_RESULT_SUCCESS) {
        std::string names;
        for (uint32_t i = 0; i < ni; i++) names += std::string(i ? ", " : "") + inames[i];
        logf("vk: XeSS: its instance wants Vulkan %u.%u and %s", VK_API_VERSION_MAJOR(min_api), VK_API_VERSION_MINOR(min_api),
             names.empty() ? "no extensions" : names.c_str());
    }
    uint32_t n = 0;
    const char* const* names = nullptr;
    if (l.device_extensions(dev.instance, dev.physical, &n, &names) != XESS_RESULT_SUCCESS) {
        logf("vk: XeSS: its device extensions could not be listed: off");
        return;
    }
    std::string list, missing;
    for (uint32_t i = 0; i < n; i++) {
        list += std::string(list.empty() ? "" : ", ") + names[i];
        bool has = false;
        for (const auto& e : all) has |= !strcmp(e.extensionName, names[i]);
        if (!has) missing += std::string(missing.empty() ? "" : ", ") + names[i];
    }
    if (!missing.empty()) {
        logf("vk: XeSS: the device lacks %s: off", missing.c_str());
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        bool dup = false;
        for (const char* w : want) dup |= !strcmp(w, names[i]);
        if (!dup) want.push_back(names[i]);
    }
    l.device_ready = true;   // (until the features: xess_device_features)
    logf("vk: XeSS %s: device extensions %s", l.version, list.empty() ? "none" : list.c_str());
}

const void* xess_device_features(const void* next) {
    Library& l = lib();
    if (!xess_requested() || !l.ok || !l.device_ready) return next;
    void* chain = const_cast<void*>(next);
    if (l.device_features(dev.instance, dev.physical, &chain) != XESS_RESULT_SUCCESS) {
        logf("vk: XeSS: its device features could not be added: off");
        l.device_ready = false;
        return next;
    }
    logf("vk: XeSS: device features added");
    return chain;
}

const TemporalEngine* xess_engine() { return &kEngine; }

}  // namespace mkwvk

#else   // !_WIN32

namespace mkwvk {
bool xess_requested() { return false; }
bool xess_active() { return false; }
void xess_device_extensions(std::vector<const char*>&, const std::vector<VkExtensionProperties>&) {}
const void* xess_device_features(const void* next) { return next; }
const TemporalEngine* xess_engine() { return nullptr; }
}  // namespace mkwvk

#endif
