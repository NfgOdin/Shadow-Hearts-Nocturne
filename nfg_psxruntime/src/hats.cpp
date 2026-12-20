// Written by NFG.
#include "psx/hats.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

namespace psx::hats {
namespace {

using model_swap::GlbModel;
using model_swap::GlbVertex;

constexpr float kPi = 3.14159265358979f;

struct V3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 unit(V3 a) {
    const float l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    return (l > 1e-8f) ? a * (1.0f / l) : V3{0.0f, 1.0f, 0.0f};
}

// Every built-in hat has one texture: a 16 texel wide strip of slightly noisy colour per material.
struct Colour {
    float r, g, b, noise;  // noise: how far a texel can be darker
};
constexpr int kStrip = 16, kTexHeight = 64;

model_swap::GlbTexture strips(const std::vector<Colour> &colours) {
    model_swap::GlbTexture t;
    t.width = kStrip * static_cast<int>(colours.size());
    t.height = kTexHeight;
    t.rgba.reserve(static_cast<std::size_t>(t.width * t.height * 4));
    std::uint32_t seed = 0x5A17Au;
    for (int y = 0; y < t.height; ++y) {
        for (int x = 0; x < t.width; ++x) {
            const Colour &col = colours[static_cast<std::size_t>(x / kStrip)];
            seed = seed * 1664525u + 1013904223u;
            const float shade = 1.0f - col.noise * static_cast<float>((seed >> 16) & 0xFFu) / 255.0f;
            for (const float v : {col.r, col.g, col.b}) t.rgba.push_back(static_cast<std::uint8_t>(v * shade));
            t.rgba.push_back(255);
        }
    }
    return t;
}

// A grid of rings, each closed around the angle a. at(v, a, normal) gives a point and its normal, v from 0 to 1.
template <typename F>
void add_rings(GlbModel &m, int rings, int sides, int strip, F &&at) {
    const float strip_w = static_cast<float>(kStrip) / static_cast<float>(m.albedo.width);
    const auto base = static_cast<std::uint32_t>(m.vertices.size());
    for (int r = 0; r <= rings; ++r) {
        for (int s = 0; s <= sides; ++s) {
            const float v = static_cast<float>(r) / static_cast<float>(rings);
            const float u = static_cast<float>(s) / static_cast<float>(sides);
            V3 n;
            const V3 p = at(v, u * 2.0f * kPi, n);
            GlbVertex gv;
            gv.px = p.x; gv.py = p.y; gv.pz = p.z;
            gv.nx = n.x; gv.ny = n.y; gv.nz = n.z;
            gv.u = strip_w * (static_cast<float>(strip) + 0.1f + 0.8f * u);  // off the edges, so strips do not bleed
            gv.v = v;
            m.vertices.push_back(gv);
        }
    }
    const auto row = static_cast<std::uint32_t>(sides + 1);
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < sides; ++s) {
            const std::uint32_t a = base + static_cast<std::uint32_t>(r) * row + static_cast<std::uint32_t>(s);
            m.indices.insert(m.indices.end(), {a, a + 1u, a + row, a + 1u, a + row + 1u, a + row});
        }
    }
}

void measure(GlbModel &m) {
    m.min_x = m.min_y = m.min_z = 1e9f;
    m.max_x = m.max_y = m.max_z = -1e9f;
    for (const GlbVertex &v : m.vertices) {
        m.min_x = std::min(m.min_x, v.px); m.max_x = std::max(m.max_x, v.px);
        m.min_y = std::min(m.min_y, v.py); m.max_y = std::max(m.max_y, v.py);
        m.min_z = std::min(m.min_z, v.pz); m.max_z = std::max(m.max_z, v.pz);
    }
}

// ---- Parts of the built-in hats ----

// Points (radius, height) turned around the hat's middle, with a hard edge at each.
void add_lathe(GlbModel &m, int strip, const std::vector<std::array<float, 2>> &line, int sides = 28) {
    for (std::size_t i = 0; i + 1 < line.size(); ++i) {
        const auto [r0, y0] = line[i];
        const auto [r1, y1] = line[i + 1];
        add_rings(m, 1, sides, strip, [&](float v, float a, V3 &n) {
            const V3 out{std::cos(a), 0.0f, std::sin(a)};
            n = unit(out * (y1 - y0) + V3{0.0f, r0 - r1, 0.0f});
            return out * (r0 + (r1 - r0) * v) + V3{0.0f, y0 + (y1 - y0) * v, 0.0f};
        });
    }
}

void add_ball(GlbModel &m, int strip, V3 at, float radius) {
    add_rings(m, 10, 16, strip, [&](float v, float a, V3 &n) {
        const float b = v * kPi;
        n = {std::sin(b) * std::cos(a), std::cos(b), std::sin(b) * std::sin(a)};
        return at + n * radius;
    });
}

// Cloth along a curve from p0 to p2, pulled towards p1. radius(t) is how wide it is there.
template <typename R>
void add_curve(GlbModel &m, int strip, V3 p0, V3 p1, V3 p2, float creases, R &&radius, int rings = 24, int sides = 28) {
    add_rings(m, rings, sides, strip, [&](float t, float a, V3 &n) {
        const V3 dir = unit((p1 - p0) * (2 * (1 - t)) + (p2 - p1) * (2 * t));
        const V3 side = unit(cross(dir, V3{0.0f, 0.0f, 1.0f}));
        const V3 ahead = cross(side, dir);
        const float fold = 1.0f + creases * std::sin(3.0f * a + 9.0f * t) * t * (1.0f - t);
        n = side * std::cos(a) + ahead * std::sin(a);
        return p0 * ((1 - t) * (1 - t)) + p1 * (2 * t * (1 - t)) + p2 * (t * t) + n * (radius(t) * fold);
    });
}

void santa(GlbModel &m) {
    m.albedo = strips({{186, 18, 24, 0.12f}, {244, 240, 230, 0.20f}});
    // The cloth rises, then folds over to the character's left and a little back.
    const V3 tip{0.74f, 0.42f, -0.26f};
    add_curve(m, 0, {0.0f, 0.06f, 0.0f}, {-0.06f, 1.25f, -0.10f}, tip, 0.2f,
              [](float t) { return 0.52f * std::pow(1.0f - t, 0.8f) + 0.035f; });
    // Fur band around the opening
    add_rings(m, 12, 32, 1, [&](float v, float a, V3 &n) {
        const float b = v * 2.0f * kPi;
        const V3 out{std::cos(a), 0.0f, std::sin(a)};
        const float lump = 1.0f + 0.05f * std::sin(11.0f * a) * std::cos(2.0f * b);
        n = out * std::cos(b) + V3{0.0f, std::sin(b), 0.0f};
        return out * (0.53f + 0.085f * lump * std::cos(b)) + V3{0.0f, 0.12f + 0.11f * lump * std::sin(b), 0.0f};
    });
    add_ball(m, 1, tip, 0.145f);
}

void elf(GlbModel &m) {
    m.albedo = strips({{28, 118, 44, 0.14f}, {190, 24, 28, 0.12f}, {232, 186, 60, 0.10f}});
    const V3 tip{-0.50f, 1.02f, -0.10f};
    add_curve(m, 0, {0.0f, 0.04f, 0.0f}, {0.10f, 1.05f, -0.08f}, tip, 0.12f,
              [](float t) { return 0.52f * (1.0f - t) + 0.03f; });
    // A red collar whose points stand out from the cloth
    add_rings(m, 1, 64, 1, [&](float v, float a, V3 &n) {
        const V3 out{std::cos(a), 0.0f, std::sin(a)};
        const float point = std::fabs(std::fmod(a * 8.0f / (2.0f * kPi), 1.0f) * 2.0f - 1.0f);
        n = unit(out + V3{0.0f, 0.4f, 0.0f});
        return out * (0.55f + 0.06f * v) + V3{0.0f, 0.01f + v * (0.10f + 0.20f * point), 0.0f};
    });
    add_ball(m, 2, tip, 0.10f);
}

void antlers(GlbModel &m) {
    m.albedo = strips({{176, 122, 74, 0.22f}, {176, 24, 28, 0.12f}, {236, 206, 190, 0.08f}});
    // A red band over the top of the head
    add_rings(m, 24, 10, 1, [&](float v, float a, V3 &n) {
        const float b = v * kPi;
        const V3 out{std::cos(b), std::sin(b), 0.0f};
        n = unit(out * std::cos(a) + V3{0.0f, 0.0f, std::sin(a)});
        return out * (0.54f + 0.025f * std::cos(a)) + V3{0.0f, 0.0f, 0.06f * std::sin(a)};
    });
    auto thin = [](float from, float to) { return [from, to](float t) { return from + (to - from) * t; }; };
    for (const float s : {-1.0f, 1.0f}) {
        auto at = [s](float x, float y, float z) { return V3{s * x, y, z}; };
        add_curve(m, 0, at(0.24f, 0.46f, 0), at(0.40f, 0.86f, -0.04f), at(0.62f, 1.22f, 0.04f), 0.0f, thin(0.075f, 0.034f), 12, 10);
        add_curve(m, 0, at(0.36f, 0.76f, 0), at(0.36f, 0.94f, 0.04f), at(0.26f, 1.10f, 0.06f), 0.0f, thin(0.055f, 0.028f), 8, 10);
        add_curve(m, 0, at(0.46f, 0.95f, 0), at(0.64f, 0.98f, 0), at(0.82f, 1.08f, 0.02f), 0.0f, thin(0.052f, 0.026f), 8, 10);
        // Ears, brown with a pale inside
        for (const int strip : {0, 2}) {
            const float k = strip == 0 ? 1.0f : 0.62f, front = strip == 0 ? 0.0f : 0.022f;
            add_rings(m, 10, 12, strip, [&](float v, float a, V3 &n) {
                const float wide = std::sin(v * kPi) * 0.12f * k;
                n = unit(V3{0.0f, std::sin(a) * 0.5f, std::cos(a)});
                return at(0.42f + 0.40f * (0.5f + (v - 0.5f) * k), 0.40f - 0.04f * v + wide * std::sin(a), front + 0.03f * std::cos(a) * k);
            });
        }
    }
}

void witch(GlbModel &m) {
    m.albedo = strips({{44, 36, 56, 0.25f}, {112, 44, 150, 0.12f}, {224, 180, 62, 0.08f}});
    // The brim waves a little
    auto brim = [&](float y, float up) {
        add_rings(m, 4, 40, 0, [&, y, up](float v, float a, V3 &n) {
            n = {0.0f, up, 0.0f};
            const float r = 0.48f + 0.50f * v;
            return V3{r * std::cos(a), y + v * v * 0.07f * std::sin(2.0f * a + 0.6f), r * std::sin(a)};
        });
    };
    brim(0.09f, 1.0f);
    brim(0.06f, -1.0f);
    add_curve(m, 0, {0.0f, 0.07f, 0.0f}, {0.0f, 0.98f, 0.06f}, {0.20f, 1.40f, -0.34f}, 0.35f,
              [](float t) { return 0.50f * std::pow(1.0f - t, 0.9f) + 0.012f; });
    add_lathe(m, 1, {{0.515f, 0.08f}, {0.480f, 0.24f}});
    // Buckle: four bars on the front of the band
    auto bar = [&](float x0, float x1, float y0, float y1) {
        add_rings(m, 1, 4, 2, [&](float v, float a, V3 &n) {
            const int corner = static_cast<int>(a / (0.5f * kPi) + 0.5f) % 4;
            n = {0.0f, 0.0f, 1.0f};
            return V3{corner == 0 || corner == 3 ? x0 : x1, corner < 2 ? y0 : y1, 0.49f + 0.05f * v};
        });
        const auto first = static_cast<std::uint32_t>(m.vertices.size()) - 5u;  // its front face
        m.indices.insert(m.indices.end(), {first, first + 1u, first + 2u, first, first + 2u, first + 3u});
    };
    bar(-0.11f, -0.07f, 0.07f, 0.25f);
    bar(0.07f, 0.11f, 0.07f, 0.25f);
    bar(-0.07f, 0.07f, 0.07f, 0.11f);
    bar(-0.07f, 0.07f, 0.21f, 0.25f);
}

void top_hat(GlbModel &m) {
    m.albedo = strips({{34, 33, 40, 0.22f}, {132, 22, 34, 0.12f}});
    add_lathe(m, 0, {{0.49f, 0.04f}, {0.70f, 0.02f}, {0.76f, 0.07f}, {0.74f, 0.09f}, {0.51f, 0.08f},
                     {0.49f, 0.50f}, {0.55f, 0.88f}, {0.52f, 0.90f}, {0.0f, 0.90f}}, 36);
    add_lathe(m, 1, {{0.525f, 0.08f}, {0.512f, 0.24f}}, 36);
}

void crown(GlbModel &m) {
    m.albedo = strips({{226, 176, 56, 0.10f}, {176, 22, 40, 0.06f}, {34, 70, 176, 0.06f}});
    auto wall = [&](float inset, float dir) {
        add_rings(m, 1, 80, 0, [&, inset, dir](float v, float a, V3 &n) {
            const V3 out{std::cos(a), 0.0f, std::sin(a)};
            const float point = std::fabs(std::fmod(a * 8.0f / (2.0f * kPi), 1.0f) * 2.0f - 1.0f);
            n = out * dir;
            return out * (0.53f - inset + 0.05f * v) + V3{0.0f, 0.03f + v * (0.17f + 0.22f * point), 0.0f};
        });
    };
    wall(0.0f, 1.0f);
    wall(0.02f, -1.0f);
    add_lathe(m, 0, {{0.53f, 0.02f}, {0.565f, 0.03f}, {0.565f, 0.08f}, {0.535f, 0.09f}}, 40);
    for (int i = 0; i < 8; ++i) {
        const float a = static_cast<float>(i) * kPi / 4.0f;
        add_ball(m, 0, {0.58f * std::cos(a), 0.45f, 0.58f * std::sin(a)}, 0.035f);
        add_ball(m, i % 2 == 0 ? 1 : 2, {0.55f * std::cos(a), 0.17f, 0.55f * std::sin(a)}, 0.045f);
    }
}

// Scales a loaded hat so its opening is 1 wide, centred, with the lowest point at y = 0. The opening is taken from the
// lowest fifth of the model, so a tall or drooping top does not count.
void normalise(GlbModel &m) {
    measure(m);
    const float cut = m.min_y + 0.2f * (m.max_y - m.min_y);
    float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
    for (const GlbVertex &v : m.vertices) {
        if (v.py > cut) continue;
        x0 = std::min(x0, v.px); x1 = std::max(x1, v.px);
        z0 = std::min(z0, v.pz); z1 = std::max(z1, v.pz);
    }
    const float width = std::max({x1 - x0, z1 - z0, 1e-5f});
    const float s = 1.0f / width, cx = 0.5f * (x0 + x1), cz = 0.5f * (z0 + z1), y0 = m.min_y;
    for (GlbVertex &v : m.vertices) {
        v.px = (v.px - cx) * s;
        v.py = (v.py - y0) * s;
        v.pz = (v.pz - cz) * s;
    }
    measure(m);
}

}  // namespace

bool make_builtin(const std::string &id, Hat &out) {
    static constexpr struct {
        const char *id;
        void (*build)(GlbModel &);
    } kMakers[] = {{"santa", santa}, {"elf", elf}, {"antlers", antlers}, {"witch", witch}, {"tophat", top_hat}, {"crown", crown}};
    for (const auto &maker : kMakers) {
        if (id != maker.id) continue;
        out = Hat{};
        maker.build(out.model);
        measure(out.model);
        out.model.source_path = "builtin:" + id;
        out.model.diagnostic_summary = std::to_string(out.model.triangle_count()) + " tris, built in";
        return true;
    }
    return false;
}

Fit parse_fit(const std::string &text) {
    Fit f;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key;
        for (char c : line.substr(0, eq))
            if (c != ' ' && c != '\t') key.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        const std::string value = line.substr(eq + 1);
        char *end = nullptr;
        const float v = std::strtof(value.c_str(), &end);
        if (end == value.c_str() || !std::isfinite(v)) continue;
        if (key == "size") f.size = std::clamp(v, 0.1f, 10.0f);
        else if (key == "up") f.up = std::clamp(v, -5.0f, 5.0f);
        else if (key == "forward") f.forward = std::clamp(v, -5.0f, 5.0f);
        else if (key == "left") f.left = std::clamp(v, -5.0f, 5.0f);
        else if (key == "pitch") f.pitch = std::clamp(v, -180.0f, 180.0f);
        else if (key == "roll") f.roll = std::clamp(v, -180.0f, 180.0f);
        else if (key == "turn") f.turn = std::clamp(v, -180.0f, 180.0f);
    }
    return f;
}

bool load(const std::filesystem::path &path, Hat &out, std::string *err) {
    out = Hat{};
    if (!model_swap::load_glb_file(path, out.model, err, /*prop=*/true)) return false;
    normalise(out.model);
    std::filesystem::path ini = path;
    ini.replace_extension(".ini");
    std::ifstream in(ini);
    if (in) {
        std::ostringstream text;
        text << in.rdbuf();
        out.fit = parse_fit(text.str());
    }
    return true;
}

std::array<float, 16> place(const Worn &worn, const model_swap::Ps1BonePose &head, const Head &shape) {
    const Fit base = worn.hat ? worn.hat->fit : Fit{};
    const Fit &own = worn.player;
    constexpr float rad = kPi / 180.0f;
    const float px = (base.pitch + own.pitch) * rad, rz = -(base.roll + own.roll) * rad, ty = (base.turn + own.turn) * rad;
    auto turn = [&](V3 v) {
        v = {v.x * std::cos(ty) + v.z * std::sin(ty), v.y, -v.x * std::sin(ty) + v.z * std::cos(ty)};
        v = {v.x * std::cos(rz) - v.y * std::sin(rz), v.x * std::sin(rz) + v.y * std::cos(rz), v.z};
        return V3{v.x, v.y * std::cos(px) - v.z * std::sin(px), v.y * std::sin(px) + v.z * std::cos(px)};
    };
    // A PS1 bone has +X to the character's left, +Y down and +Z to the back.
    auto to_camera = [&](V3 v) {
        const float b[3] = {v.x, -v.y, -v.z};
        const float *r = head.rt;
        return V3{r[0] * b[0] + r[1] * b[1] + r[2] * b[2], r[3] * b[0] + r[4] * b[1] + r[5] * b[2],
                  r[6] * b[0] + r[7] * b[1] + r[8] * b[2]};
    };
    const float scale = shape.width * base.size * own.size;
    const V3 cx = to_camera(turn({scale, 0, 0})), cy = to_camera(turn({0, scale, 0})), cz = to_camera(turn({0, 0, scale}));
    const V3 at = V3{head.tr[0], head.tr[1], head.tr[2]} +
                  to_camera({(base.left + own.left) * shape.width, shape.up + (base.up + own.up) * shape.width,
                             shape.forward + (base.forward + own.forward) * shape.width});
    return {cx.x, cx.y, cx.z, 0, cy.x, cy.y, cy.z, 0, cz.x, cz.y, cz.z, 0, at.x, at.y, at.z, 1};
}

ModelHead measure_head(const GlbModel &model) {
    ModelHead out;
    const std::size_t n = std::min<std::size_t>(model.joints.size(), static_cast<std::size_t>(model_swap::kMaxSkinBones));
    for (std::size_t i = 0; i < n && out.joint < 0; ++i)
        if (model.joints[i].humanoid == model_swap::HumanoidBone::Head) out.joint = static_cast<int>(i);
    if (out.joint < 0) return out;

    const auto &at = model.joints[static_cast<std::size_t>(out.joint)].bind_pos;
    auto on_head = [&](const GlbVertex &v) { return v.joints[0] == out.joint && v.weights[0] > 0.5f; };
    float top = at[1];
    for (const GlbVertex &v : model.vertices)
        if (on_head(v)) top = std::max(top, v.py);
    // The upper half of the skull only, which leaves out long hair and the neck
    const float half = at[1] + 0.5f * (top - at[1]);
    std::vector<float> xs, zs;
    for (const GlbVertex &v : model.vertices) {
        if (!on_head(v) || v.py < half) continue;
        xs.push_back(v.px);
        zs.push_back((v.pz - at[2]) * model.front_sign);
    }
    if (xs.size() < 8 || top <= at[1]) return out;
    std::sort(xs.begin(), xs.end());
    std::sort(zs.begin(), zs.end());
    const std::size_t cut = xs.size() / 20;  // loose strands at either end
    const float wide = xs[xs.size() - 1 - cut] - xs[cut], front = zs[zs.size() - 1 - cut], back = zs[cut];
    // Big hair is still not a big head: people's heads are about a tenth as wide as they are tall.
    const float tall = model.max_y - model.min_y;
    out.shape.width = std::clamp(std::max(wide, front - back), 0.09f * tall, 0.12f * tall);
    out.shape.up = std::min(0.62f * (top - at[1]), 0.07f * tall);
    out.shape.forward = std::max(0.5f * (front + back), front - 0.5f * out.shape.width);
    return out;
}

bool pose_head(const GlbModel &model, const model_swap::ModelDrawParams &p, const ModelHead &head,
               model_swap::Ps1BonePose &pose, Head &shape) {
    if (!p.has_ps1_skeleton || !model.has_skin || head.joint < 0 || head.shape.width <= 0.0f) return false;
    std::array<std::array<float, 16>, model_swap::kMaxSkinBones> mats{};
    model_swap::evaluate_skin_matrices(model, p, mats);
    const auto &m = mats[static_cast<std::size_t>(head.joint)];
    const auto &joint = model.joints[static_cast<std::size_t>(head.joint)].bind_pos;
    const float scale = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
    if (scale < 1e-6f) return false;
    // glTF space to PS1 bone space: left_sign on X, and Y and Z turned round
    const float flip[3] = {model.left_sign / scale, -1.0f / scale, -model.front_sign / scale};
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) pose.rt[r * 3 + c] = m[c * 4 + r] * flip[c];
        pose.tr[r] = m[r] * joint[0] + m[4 + r] * joint[1] + m[8 + r] * joint[2] + m[12 + r];
    }
    shape = {head.shape.up * scale, head.shape.forward * scale, head.shape.width * scale};
    return true;
}

}  // namespace psx::hats
