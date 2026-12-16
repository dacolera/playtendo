-- Schema do banco de perfis (games.db), conforme docs/SPEC.md secao 5.
-- Chave: SHA-1 da ROM normalizada (sem header iNES/SMC; N64 em big-endian .z64).
CREATE TABLE games (
    sha1 TEXT PRIMARY KEY,
    crc32 TEXT NOT NULL,
    system TEXT CHECK(system IN ('NES', 'SNES', 'N64')) NOT NULL,
    title TEXT NOT NULL,
    region TEXT NOT NULL,               -- 'NTSC-U', 'NTSC-J', 'PAL'

    -- Performance & Acuracia
    run_ahead_frames INTEGER DEFAULT 1, -- 0, 1 ou 2 frames (automatico por jogo)
    cpu_overclock_pct INTEGER DEFAULT 100,

    -- Hardware & Perifericos Especificos
    input_profile TEXT DEFAULT 'STANDARD', -- 'STANDARD', 'N64_FPS', 'N64_FIGHTING', 'NES_ZAPPER', 'SNES_MOUSE'
    n64_expansion_pak BOOLEAN DEFAULT 0,
    n64_pak_type TEXT DEFAULT 'NONE',      -- 'NONE', 'CONTROLLER_PAK', 'RUMBLE_PAK', 'TRANSFER_PAK'

    -- Pipeline Grafico Vulkan
    aspect_ratio TEXT DEFAULT '4:3',       -- '4:3' ou '16:9_TRUE'
    n64_upscale_factor INTEGER DEFAULT 4,  -- 1, 2 ou 4
    n64_vi_aa BOOLEAN DEFAULT 1,

    -- Patches Binarios (Widescreen / Correcoes)
    patch_ips_blob BLOB DEFAULT NULL
);

CREATE INDEX idx_games_crc32 ON games(crc32);
