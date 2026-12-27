// cores.js: written by tools/write_core_manifest.mjs from the built cores
// (build.sh runs it). Don't edit by hand.
// Core URL -> what the player needs before a game is loaded.
export const CORE_INFO = {
  "cores/gb.wasm": {
    "system_id": "gb",
    "core_version": "1.0.0",
    "bios": 1,
    "buttons": 3135,
    "ports": 4,
    "channels": [
      "Pulse 1",
      "Pulse 2",
      "Wave",
      "Noise"
    ]
  },
  "cores/gba.wasm": {
    "system_id": "gba",
    "core_version": "1.0.0",
    "bios": 1,
    "buttons": 3903,
    "ports": 1,
    "channels": [
      "Pulse 1",
      "Pulse 2",
      "Wave",
      "Noise",
      "Direct A",
      "Direct B"
    ]
  },
  "cores/gw.wasm": {
    "system_id": "gw",
    "core_version": "1.0.0",
    "bios": 0,
    "buttons": 16255,
    "ports": 2,
    "channels": [
      "Speaker"
    ]
  },
  "cores/n64.wasm": {
    "system_id": "n64",
    "core_version": "0.1.0",
    "bios": 0,
    "buttons": 1046399,
    "ports": 4,
    "channels": [
      "Sound"
    ]
  },
  "cores/nes.wasm": {
    "system_id": "nes",
    "core_version": "1.0.0",
    "bios": 1,
    "buttons": 3135,
    "ports": 4,
    "channels": [
      "Pulse 1",
      "Pulse 2",
      "Triangle",
      "Noise",
      "DMC",
      "Cartridge"
    ]
  },
  "cores/pm.wasm": {
    "system_id": "pm",
    "core_version": "1.0.0",
    "bios": 1,
    "buttons": 2879,
    "ports": 1,
    "channels": [
      "Speaker"
    ]
  },
  "cores/snes.wasm": {
    "system_id": "snes",
    "core_version": "1.0.0",
    "bios": 1,
    "buttons": 4095,
    "ports": 5,
    "channels": [
      "Voice 1",
      "Voice 2",
      "Voice 3",
      "Voice 4",
      "Voice 5",
      "Voice 6",
      "Voice 7",
      "Voice 8"
    ]
  },
  "cores/test.wasm": {
    "system_id": "test",
    "core_version": "1.0.0",
    "bios": 1,
    "buttons": 4095,
    "ports": 2,
    "channels": [
      "Tone",
      "Noise"
    ]
  },
  "cores/vb.wasm": {
    "system_id": "vb",
    "core_version": "1.0.0",
    "bios": 0,
    "buttons": 65343,
    "ports": 1,
    "channels": [
      "Wave 1",
      "Wave 2",
      "Wave 3",
      "Wave 4",
      "Sweep",
      "Noise"
    ]
  }
};
