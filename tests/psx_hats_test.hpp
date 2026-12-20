// Written by NFG.
// Koudelka hats: the built-in Santa hat, the fit file, placing a hat on a head bone, and loading one from a file.
// Part of nfg_psxgpuspu_test. The file it loads is a made-up .gltf written to the temp folder.
#pragma once

#include "../host/kdl_hat_list.hpp"
#include "psx/hats.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace hats_test {

inline int failures = 0;

inline void expect(const char *label, bool ok) {
    if (ok) return;
    std::fprintf(stderr, "[FAIL] %s\n", label);
    ++failures;
}
inline bool near_to(float a, float b, float tol = 1e-3f) { return std::fabs(a - b) <= tol; }

inline void santa() {
    // Every hat in the list can be made, and fits the same checks
    for (const auto &b : kdl_hats::kBuiltins) {
        psx::hats::Hat h;
        const bool made = psx::hats::make_builtin(b.id, h);
        bool good = made && h.model.valid() && h.model.albedo.valid();
        for (const auto i : h.model.indices) good = good && i < h.model.vertices.size();
        for (const auto &v : h.model.vertices) {
            good = good && near_to(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz, 1.0f, 1e-2f) && v.u >= 0.0f && v.u <= 1.0f;
            good = good && std::fabs(v.px) < 1.2f && v.py > -0.2f && v.py < 1.6f && std::fabs(v.pz) < 1.2f;
        }
        expect(b.id, good);
    }
    psx::hats::Hat hat;
    expect("an unknown built-in hat is refused", !psx::hats::make_builtin("fez", hat));
    psx::hats::make_builtin("santa", hat);
    const auto &m = hat.model;
    expect("Santa hat has triangles and a texture", m.valid() && m.albedo.valid());
    bool in_range = true, unit_normals = true;
    for (const auto i : m.indices) in_range = in_range && i < m.vertices.size();
    for (const auto &v : m.vertices)
        unit_normals = unit_normals && near_to(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz, 1.0f, 1e-2f);
    expect("Santa hat indices stay inside the vertices", in_range);
    expect("Santa hat normals have length 1", unit_normals);
    expect("Santa hat sits on y = 0", near_to(m.min_y, 0.0f, 0.02f));
    expect("Santa hat droops to the character's left", m.max_x > -m.min_x);
}

inline void fit_file() {
    const auto f = psx::hats::parse_fit("size = 1.5\r\n Up=-0.25\npitch = abc\nroll = 900\nnonsense\ncolour = 3\n");
    expect("fit: size", near_to(f.size, 1.5f));
    expect("fit: names ignore case and spaces", near_to(f.up, -0.25f));
    expect("fit: not a number keeps the default", near_to(f.pitch, 0.0f));
    expect("fit: angles are clamped", near_to(f.roll, 180.0f));
}

inline void placing() {
    psx::hats::Hat hat;
    psx::hats::Worn worn;
    worn.hat = &hat;
    worn.player.left = 0.5f;
    psx::model_swap::Ps1BonePose head;  // looking away from the camera: the bone's axes are the camera's
    head.tr[0] = 10.0f; head.tr[1] = 20.0f; head.tr[2] = 3000.0f;
    const auto m = psx::hats::place(worn, head, {100.0f, 30.0f, 200.0f});
    expect("place: left moves along the bone's +X", near_to(m[12], 110.0f));
    expect("place: up is the PS1's -Y", near_to(m[13], -80.0f));
    expect("place: forward is the bone's -Z", near_to(m[14], 2970.0f));
    expect("place: the opening is as wide as the head", near_to(m[0], 200.0f) && near_to(m[5], -200.0f));
    worn.player = {};
    worn.player.pitch = 90.0f;
    const auto p = psx::hats::place(worn, head, {100.0f, 0.0f, 200.0f});
    expect("place: pitch tips the top towards the face", p[6] < -199.0f);
    worn.player = {};
    worn.player.roll = 90.0f;
    const auto r = psx::hats::place(worn, head, {100.0f, 0.0f, 200.0f});
    expect("place: roll tips the top to the left", r[4] > 199.0f);
}

inline std::string base64(const std::string &in) {
    static const char *abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < in.size(); i += 3) {
        std::uint32_t v = 0;
        for (std::size_t k = 0; k < 3; ++k) v = (v << 8) | (i + k < in.size() ? static_cast<std::uint8_t>(in[i + k]) : 0u);
        for (std::size_t k = 0; k < 4; ++k) out += (i + k > in.size()) ? '=' : abc[(v >> (18 - 6 * k)) & 63u];
    }
    return out;
}

// One triangle used by two nodes: a red one, and a green one that its node puts 4 higher.
inline void own_file() {
    namespace fs = std::filesystem;
    const float tri[9] = {-2, 0, 0, 2, 0, 0, 0, 1, 0};
    const std::string data = base64(std::string(reinterpret_cast<const char *>(tri), sizeof(tri)));
    const std::string attr = R"("attributes":{"POSITION":0},"material":)";
    const std::string gltf = R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0,1]}],"nodes":[{"mesh":0},{"mesh":1,"translation":[0,4,0]}],)"
        R"("meshes":[{"primitives":[{)" + attr + R"(0}]},{"primitives":[{)" + attr + R"(1}]}],)"
        R"("materials":[{"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]}},{"pbrMetallicRoughness":{"baseColorFactor":[0,1,0,1]}}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[-2,0,0],"max":[2,1,0]}],)"
        R"("bufferViews":[{"buffer":0,"byteLength":36}],"buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,)" +
        data + R"("}]})";
    const fs::path dir = fs::temp_directory_path() / "nfg_hats_test";
    const fs::path name = kdl_hats::from_utf8("\xE5\xB8\xBD\xE5\xAD\x90.gltf"), fit_name = kdl_hats::from_utf8("\xE5\xB8\xBD\xE5\xAD\x90.ini");  // a Japanese file name
    fs::create_directories(dir);
    std::ofstream(dir / name, std::ios::binary) << gltf;
    std::ofstream(dir / fit_name) << "size = 1.25\n";

    psx::hats::Hat hat;
    std::string err;
    expect("own hat: loads", psx::hats::load(dir / name, hat, &err));
    expect("own hat: both parts", hat.model.vertices.size() == 6);
    expect("own hat: the opening becomes 1 wide", near_to(hat.model.max_x - hat.model.min_x, 1.0f));
    expect("own hat: a part moved by its node stays moved", near_to(hat.model.max_y, 1.25f));
    const auto &tex = hat.model.albedo;
    expect("own hat: one texel per material colour",
           tex.width == 2 && tex.rgba.size() == 8 && tex.rgba[0] == 255 && tex.rgba[1] == 0 && tex.rgba[4] == 0 && tex.rgba[5] == 255);
    expect("own hat: the .ini beside it is read", near_to(hat.fit.size, 1.25f));
    expect("own hat: a missing file fails", !psx::hats::load(dir / "nothing.gltf", hat, &err) && !err.empty());
    std::error_code ec;
    fs::remove_all(dir, ec);
}

inline void picking() {
    namespace fs = std::filesystem;
    kdl_hats::Choice c;
    expect("hats are off at first", !c.on && c.hat[0] == "santa");
    expect("settings: other keys are left alone", !kdl_hats::read_setting(c, "kdl_subtitles", "on"));
    kdl_hats::read_setting(c, "kdl_hats", "on");
    kdl_hats::read_setting(c, "kdl_hat_edward", "My Hat.glb");
    kdl_hats::read_setting(c, "kdl_hat_edward_size", "9000");
    kdl_hats::read_setting(c, "kdl_hat_james_height", "-15");
    expect("settings: read and clamped", c.on && c.hat[1] == "My Hat.glb" && c.size[1] == kdl_hats::kSizeMax);
    expect("settings: size and height are per character", c.size[0] == 100 && c.size[2] == 100 && c.height[2] == -15 && c.height[0] == 0 && c.height[1] == 0);
    kdl_hats::Choice back;
    kdl_hats::write_settings(c, [&](const std::string &k, const std::string &v) { kdl_hats::read_setting(back, k, v); });
    expect("settings: written and read back the same", back == c);

    const fs::path root = fs::temp_directory_path() / "nfg_hat_list_test", dir = root / "hats";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root);
    std::ofstream(root / "fez.glb", std::ios::binary) << "glTF....";
    std::ofstream(root / "fez.ini") << "size = 1.1\n";
    std::ofstream(root / "notes.glb", std::ios::binary) << "just text";
    const std::size_t builtin = kdl_hats::list(dir).size();
    expect("list: no hat and the built-in ones without a folder", builtin == std::size(kdl_hats::kBuiltins) + 1);
    std::string id, again;
    expect("add: copies the model and its fit", kdl_hats::add(root / "fez.glb", dir, id) == kdl_hats::Added::ok && id == "fez.glb" &&
                                                  fs::exists(dir / "fez.ini"));
    expect("add: a second one does not replace the first", kdl_hats::add(root / "fez.glb", dir, again) == kdl_hats::Added::ok && again == "fez 2.glb");
    expect("add: something else is refused", kdl_hats::add(root / "notes.glb", dir, id) == kdl_hats::Added::not_a_model);
    std::ofstream(root / "loose.gltf") << R"({"asset":{"version":"2.0"},"buffers":[{"uri":"loose.bin"}]})";
    std::ofstream(root / "whole.gltf") << R"({"asset":{"version":"2.0"},"buffers":[{"uri": "data:,x"}]})";
    expect("add: a .gltf needs its data inside", !kdl_hats::can_add(root / "loose.gltf") && kdl_hats::can_add(root / "whole.gltf"));
    const auto items = kdl_hats::list(dir);
    expect("list: own hats come last", items.size() == builtin + 2 && items[builtin].label == "fez 2" && items.back().label == "fez");
    expect("step: around the end and back", kdl_hats::step(items, "fez.glb", 1) == "none" && kdl_hats::step(items, "none", -1) == "fez.glb");
    expect("step: from a hat that is gone", kdl_hats::step(items, "gone.glb", 1) == "none");
    fs::remove_all(root, ec);
}

inline int run() {
    picking();
    santa();
    fit_file();
    placing();
    own_file();
    return failures;
}

}  // namespace hats_test
