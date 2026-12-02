#pragma once
#include <stdint.h>

struct PetPalette { uint16_t white, cream, orange, ink, eye; };

static constexpr PetPalette PET_PALETTES[] = {
    {0xFFDD, 0xFE30, 0xF489, 0x2906, 0x2906},
    {0xFE2F, 0xECA9, 0xCB05, 0x4123, 0x2906},
    {0xB61B, 0x8CF8, 0x6BB4, 0x2148, 0x2148},
    {0xFFDD, 0xF50A, 0x41C8, 0x2906, 0x2906},
    {0xF739, 0xCD50, 0x5A06, 0x3124, 0x22F7},
    {0x4A8D, 0x39EA, 0x6B91, 0x94F8, 0xFEA8},
    {0xFEDC, 0xFD79, 0xEB93, 0x5948, 0x5948}
};

constexpr uint8_t encodePetStage(uint8_t stage, uint8_t skin) { return (stage & 3) | (skin << 4); }
constexpr uint8_t petStageOf(uint8_t encoded) { return encoded & 3; }
constexpr uint8_t petSkinOf(uint8_t encoded) {
  const uint8_t skin = (encoded >> 4) & 7;
  return skin < 7 ? skin : 0;
}

constexpr const PetPalette& petPalette(uint8_t encoded) { return PET_PALETTES[petSkinOf(encoded)]; }
