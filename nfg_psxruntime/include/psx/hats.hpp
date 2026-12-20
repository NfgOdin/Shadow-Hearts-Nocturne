// Written by NFG.
#pragma once

// [BETA] Koudelka hats: a small model pinned to a character's head bone, on the original PS1 model or on a swapped .glb.
// The built-in hats are made here in code. Any other hat is a .glb or .gltf the player adds, with an optional .ini next to it
// for size and position. Drawing is in gpu_hats.cpp.

#include "psx/model_swap.hpp"

#include <array>
#include <filesystem>
#include <string>

namespace psx::hats {

// How a hat sits. Offsets are in head widths and angles in degrees, so one fit suits every character.
struct Fit {
    float size = 1.0f;     // 1 = the hat's opening is as wide as the head
    float up = 0.0f;
    float forward = 0.0f;
    float left = 0.0f;     // the character's own left
    float pitch = 0.0f;    // + tips the hat towards the face
    float roll = 0.0f;     // + tips it towards the character's left
    float turn = 0.0f;
};

// Where a brim rests on a head, measured from the head joint.
struct Head {
    float up = 0.0f;
    float forward = 0.0f;
    float width = 0.0f;
};
// PS1 units, in the order of model_swap::kSwapCharacters. Measured with NFG_HAT_LOG=1, then set by eye.
inline constexpr std::array<Head, model_swap::kSwapCharacterCount> kHeads{{
    {92.0f, 0.0f, 195.0f},
    {84.0f, 5.0f, 182.0f},
    {80.0f, 5.0f, 180.0f},
}};

struct Hat {
    model_swap::GlbModel model;  // scaled so the opening is 1 wide, centred on x = z = 0 with the brim at y = 0
    Fit fit;
};

// What one character wears. hat == nullptr: nothing.
struct Worn {
    const Hat *hat = nullptr;
    Fit player{};  // the player's own adjustment, on top of hat->fit
};

// A triangle of the wearer, in screen space with its depth, so the head can cover the back of the hat.
struct MaskTri {
    float x[3], y[3], z[3];
};

// Makes a built-in hat: santa, elf, antlers, witch, tophat or crown. False when id is none of them.
bool make_builtin(const std::string &id, Hat &out);

// Reads a .glb / .gltf and the .ini of the same name, if there is one.
bool load(const std::filesystem::path &path, Hat &out, std::string *err = nullptr);

// "key = number" lines: size, up, forward, left, pitch, roll, turn. Anything else is ignored.
Fit parse_fit(const std::string &text);

// Column-major matrix from hat space (+X left, +Y up, +Z front) to PS1 camera space.
std::array<float, 16> place(const Worn &worn, const model_swap::Ps1BonePose &head, const Head &shape);

// The head of a swapped model. measure_head goes through every vertex, so its result is kept; width 0 means the model
// has no usable head joint. Units are the model's own.
struct ModelHead {
    int joint = -1;
    Head shape{};
};
ModelHead measure_head(const model_swap::GlbModel &model);
// Where that head is this frame, from the same skin matrices the model is drawn with, and its shape in PS1 units.
bool pose_head(const model_swap::GlbModel &model, const model_swap::ModelDrawParams &p, const ModelHead &head,
               model_swap::Ps1BonePose &pose, Head &shape);

}  // namespace psx::hats
