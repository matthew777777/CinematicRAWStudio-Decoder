// SPDX-License-Identifier: Apache-2.0
//
// SPEC 2.1 noise models and 2.2 hot pixels: how Clip resolves them, and the
// NoiseProfile tag and FixBadPixelsList opcode that DNG export writes.
#include "common/Clip.h"
#include "Crc32c.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;

static int failures = 0;
static void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL %s\n", what); ++failures; }
}
static bool near(double a, double b) { return std::abs(a - b) <= 1e-9 * std::max(1.0, std::abs(b)); }

static void le(std::vector<uint8_t>& b, uint64_t v, int n) { for (int i = 0; i < n; ++i) b.push_back(uint8_t(v >> (8 * i))); }
static void chunk(std::vector<uint8_t>& b, const char* t, const std::string& p) {
    b.insert(b.end(), t, t + 4); le(b, 0, 4); le(b, p.size(), 8); b.insert(b.end(), p.begin(), p.end());
    le(b, craw::detail::crc32c(reinterpret_cast<const uint8_t*>(p.data()), p.size()), 4);
}
static std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }

// One-frame take (80 x 64 GBRG golden payload) without index or trailer.
static fs::path take(const std::string& meta, const std::string& frameMeta) {
    static const std::string payload = slurp(fs::path(CRAW_VECTORS_DIR) / "dcg14_gbrg_codec1.payload");
    if (payload.empty()) throw std::runtime_error("missing golden vector");
    std::vector<uint8_t> b{'C', 'R', 'A', 'W', 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    chunk(b, "META", meta);
    std::string f;
    for (int i = 0; i < 16; ++i) f += '\0';
    for (int i = 0; i < 4; ++i) f += char(frameMeta.size() >> (8 * i));
    chunk(b, "FRAM", f + frameMeta + payload);
    const fs::path path = fs::temp_directory_path() / "craw_metadata_test.craw";
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), b.size());
    return path;
}

struct Tag { uint16_t type = 0; uint32_t count = 0; const uint8_t* data = nullptr; };
static Tag findTag(const std::vector<uint8_t>& dng, uint16_t tag) {
    auto u16 = [&](size_t p) { return unsigned(dng[p]) | unsigned(dng[p + 1]) << 8; };
    auto u32 = [&](size_t p) { return u16(p) | uint32_t(u16(p + 2)) << 16; };
    const size_t ifd = u32(4);
    for (unsigned n = 0; n < u16(ifd); ++n) {
        const size_t p = ifd + 2 + n * 12;
        if (u16(p) != tag) continue;
        const uint32_t count = u32(p + 4), type = u16(p + 2);
        const size_t size = count * (type == 12 ? 8 : 1);
        return {static_cast<uint16_t>(type), count, size <= 4 ? &dng[p + 8] : &dng[u32(p + 8)]};
    }
    return {};
}
static uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

int main() {
    try {
        const std::string sensor = R"("cfa":"GBRG","white_level":16383,"black_level":[1024,1024,1024,1024])";
        {  // Frame model wins; DNG gets NoiseProfile R, G, B and the hot pixels.
            const auto path = take(R"({"sensor":{)" + sensor + R"(,"hot_pixels":[[3,1],[0,0],[500,0],[1,2,3]]}})",
                                   R"({"iso":200,"hot_pixels":[[1,1],[3,1]],"noise_model":{"read_var":[4,5,6,7],"gain":2,"source":"measured"}})");
            craw::tools::Clip clip(path.string());
            const auto f = clip.frameMeta(0);
            check(f.noise.valid && f.noise.source == "measured" && f.noise.readVar[3] == 7 && f.noise.gain[0] == 2 &&
                  f.noise.black[0] == 1024, "frame noise_model");
            check(near(f.noise.variance(1124, 1), 5 + 2 * 100), "variance");
            check(f.hotPixels.size() == 3 && f.hotPixels[0] == std::array<uint32_t, 2>{0, 0} &&
                  f.hotPixels[1] == std::array<uint32_t, 2>{1, 1} && f.hotPixels[2] == std::array<uint32_t, 2>{3, 1}, "hot pixel union");
            const auto dng = clip.frameDng(0);
            const Tag np = findTag(dng, 51041);
            check(np.type == 12 && np.count == 6, "NoiseProfile tag");
            if (np.data) {
                double v[6];
                std::memcpy(v, np.data, 48);
                // GBRG: Gb at cell 0, B at 1, R at 2, Gr at 3; range 16383 - 1024.
                const double r = 15359;
                check(near(v[0], 2 / r) && near(v[1], 6 / (r * r)) && near(v[3], 5.5 / (r * r)) && near(v[5], 5 / (r * r)),
                      "NoiseProfile values");
            }
            const Tag ops = findTag(dng, 51008);
            check(ops.data && be32(ops.data) == 1 && be32(ops.data + 4) == 5, "FixBadPixelsList opcode");
            if (ops.data) {
                const uint8_t* p = ops.data + 20;
                check(be32(p) == 2 && be32(p + 4) == 3 && be32(p + 8) == 0, "BayerPhase and counts");
                check(be32(p + 12) == 0 && be32(p + 16) == 0 && be32(p + 20) == 1 && be32(p + 24) == 1 &&
                      be32(p + 28) == 1 && be32(p + 32) == 3, "bad points (row, column)");
            }
            fs::remove(path);
        }
        {  // ISO table: interpolated, clamped at the ends; a malformed frame model is ignored.
            const std::string meta = R"({"sensor":{)" + sensor +
                R"(,"noise_model":{"type":"iso_table","source":"estimated","entries":[{"iso":100,"read_var":1,"gain":0.1},{"iso":400,"read_var":4,"gain":0.4}]}}})";
            for (const auto& [fm, rv] : {std::pair{std::string(R"({"iso":200,"noise_model":{"read_var":-1,"gain":1}})"), 2.0},
                                         std::pair{std::string(R"({"iso":50,"noise_model":{"type":"spline"}})"), 1.0},
                                         std::pair{std::string(R"({"iso":800})"), 4.0}}) {
                const auto path = take(meta, fm);
                const auto f = craw::tools::Clip(path.string()).frameMeta(0);
                check(f.noise.valid && near(f.noise.readVar[0], rv) && near(f.noise.gain[2], rv / 10) && f.noise.source == "estimated",
                      "iso_table");
                fs::remove(path);
            }
        }
        {  // iso_table with read variance interpolated in iso^2 (proposal vector); unknown value: linear.
            for (const auto& [interp, rv] : {std::pair{std::string("gain_iso_read_iso2"), 2.25}, std::pair{std::string("cubic"), 2.5},
                                             std::pair{std::string("linear"), 2.5}}) {
                const std::string meta = R"({"sensor":{)" + sensor + R"(,"noise_model":{"type":"iso_table","interpolation":")" + interp +
                    R"(","entries":[{"iso":100,"read_var":1,"gain":1},{"iso":200,"read_var":4,"gain":2}]}}})";
                struct Case { const char* frame; double readVar, gain; };
                for (const Case& c : {Case{R"({"iso":150})", rv, 1.5}, Case{R"({"iso":50})", 1, 1}, Case{R"({"iso":200})", 4, 2},
                                      Case{R"({"iso":400})", 4, 2}}) {
                    const auto path = take(meta, c.frame);
                    const auto f = craw::tools::Clip(path.string()).frameMeta(0);
                    check(f.noise.valid && near(f.noise.readVar[1], c.readVar) && near(f.noise.gain[3], c.gain),
                          ("iso_table " + interp + " " + c.frame).c_str());
                    fs::remove(path);
                }
            }
        }
        {  // Generator (Android noise modeler), normalised; digital gain above max_analog_iso; needs iso.
            const std::string meta = R"({"sensor":{)" + sensor +
                R"(,"noise_model":{"type":"generator","scale_a":2e-6,"scale_b":[-1e-5,-1e-5,-1e-5,-1e-5],"offset_a":1e-12,"offset_b":2e-7,"max_analog_iso":800}}})";
            const double r = 16383 - 1024;
            for (const auto& [iso, d] : {std::pair{400.0, 1.0}, std::pair{1600.0, 2.0}}) {
                const auto path = take(meta, R"({"iso":)" + std::to_string(int(iso)) + "}");
                const auto f = craw::tools::Clip(path.string()).frameMeta(0);
                check(f.noise.valid && near(f.noise.gain[1], (2e-6 * iso - 1e-5) * r) &&
                      near(f.noise.readVar[3], (1e-12 * iso * iso + 2e-7 * d * d) * r * r) && f.noise.source == "platform",
                      "generator");
                fs::remove(path);
            }
            const auto path = take(meta, "{}");
            check(!craw::tools::Clip(path.string()).frameMeta(0).noise.valid, "generator needs iso");
            fs::remove(path);
            const auto unitsPath = take(R"({"sensor":{)" + sensor + "}}",
                                        R"({"noise_model":{"units":"normalized","read_var":1e-6,"gain":1e-3}})");
            const auto u = craw::tools::Clip(unitsPath.string()).frameMeta(0);
            check(u.noise.valid && near(u.noise.gain[0], 1e-3 * r) && near(u.noise.readVar[0], 1e-6 * r * r), "normalized units");
            fs::remove(unitsPath);
        }
        {  // Noise profile (frame, flat spelling) converted to codes; no hot pixels: no opcode.
            const auto path = take(R"({"sensor":{)" + sensor + "}}",
                                   R"({"dynamic_white_level":15424,"noiseProfile":[1e-3,1e-6,1e-3,1e-6,1e-3,1e-6,1e-3,1e-6]})");
            craw::tools::Clip clip(path.string());
            const auto f = clip.frameMeta(0);
            check(f.noise.valid && f.noise.source == "platform" && near(f.noise.gain[0], 1e-3 * 14400) &&
                  near(f.noise.readVar[0], 1e-6 * 14400.0 * 14400), "noise profile conversion");
            const auto dng = clip.frameDng(0);
            check(findTag(dng, 51008).data == nullptr && findTag(dng, 51041).count == 6, "profile round trip");
            fs::remove(path);
        }
        {  // Nothing recorded: no model, no list, no tags.
            const auto path = take(R"({"sensor":{)" + sensor + "}}", "{}");
            craw::tools::Clip clip(path.string());
            check(!clip.frameMeta(0).noise.valid && clip.frameMeta(0).hotPixels.empty(), "absent");
            check(findTag(clip.frameDng(0), 51041).data == nullptr, "no NoiseProfile");
            fs::remove(path);
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    std::printf("%s metadata tests\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
