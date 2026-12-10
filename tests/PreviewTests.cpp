// SPDX-License-Identifier: Apache-2.0
// THMB previews: a stored JPEG comes back unchanged, a CRAW RGB one as its values.
#include "common/Clip.h"
#include "Crc32c.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

static void check(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
static void le(Bytes& b, uint64_t v, int n) { for (int i = 0; i < n; ++i) b.push_back(uint8_t(v >> (8 * i))); }
static void chunk(Bytes& b, const char* tag, const Bytes& p, bool goodCrc = true) {
    b.insert(b.end(), tag, tag + 4);
    le(b, 0, 4);
    le(b, p.size(), 8);
    b.insert(b.end(), p.begin(), p.end());
    le(b, craw::detail::crc32c(p.data(), p.size()) ^ (goodCrc ? 0 : 1), 4);
}

int main() {
    const fs::path path = fs::temp_directory_path() / "craw_preview_test.craw";
    int status = 0;
    try {
        std::ifstream f(fs::path(CRAW_VECTORS_DIR) / "vl_iso50_10.payload", std::ios::binary);
        const Bytes payload{std::istreambuf_iterator<char>(f), {}};
        check(!payload.empty(), "missing vectors");
        const Bytes picture{0xFF, 0xD8, 'a', 'p', 'p', 0xFF, 0xD9};
        std::ifstream g(fs::path(CRAW_VECTORS_DIR) / "dense_thumbnail_rgb8.payload", std::ios::binary);
        const Bytes rgbPicture{std::istreambuf_iterator<char>(g), {}};
        check(!rgbPicture.empty(), "missing thumbnail vector");
        std::vector<uint16_t> cells;
        craw::decodeFrame(rgbPicture.data(), rgbPicture.size(), cells);
        for (const bool rgb : {false, true})
        for (int mode = 0; mode < 4; ++mode) {  // 0 none, 1 good, 2 damaged, 3 good in a crashed take
            Bytes b{'C', 'R', 'A', 'W', 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            const std::string meta = R"({"sensor":{"cfa":"GBRG","white_level":1023,"black_level":[64,64,64,64]}})";
            chunk(b, "META", {meta.begin(), meta.end()});
            const size_t thumbAt = b.size();
            if (mode) {
                Bytes t;
                le(t, 1000, 8);
                const Bytes& stored = rgb ? rgbPicture : picture;
                t.insert(t.end(), stored.begin(), stored.end());
                chunk(b, "THMB", t, mode != 2);
            }
            const size_t frameAt = b.size();
            Bytes r;
            le(r, 0, 8);
            le(r, 1000, 8);
            le(r, 2, 4);
            r.insert(r.end(), {'{', '}'});
            r.insert(r.end(), payload.begin(), payload.end());
            chunk(b, "FRAM", r);
            if (mode != 3) {
                const size_t ix = b.size();
                Bytes i;
                le(i, mode ? 2 : 1, 4);
                if (mode) { i.insert(i.end(), {'T', 'H', 'M', 'B'}); le(i, 0, 4); le(i, thumbAt, 8); le(i, 1000, 8); }
                i.insert(i.end(), {'F', 'R', 'A', 'M'}); le(i, 0, 4); le(i, frameAt, 8); le(i, 1000, 8);
                chunk(b, "INDX", i);
                le(b, ix, 8);
                b.insert(b.end(), {'C', 'R', 'A', 'W', 'E', 'N', 'D', 0});
            }
            std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), b.size());
            const craw::tools::Clip clip(path.string());
            check(clip.reader().recovered() == (mode == 3), "unexpected recovery state");
            const bool embedded = mode == 1 || mode == 3;
            const auto jpeg = clip.reader().thumbnail();
            check(Bytes(jpeg.begin(), jpeg.end()) == (embedded && !rgb ? picture : Bytes{}), "thumbnail lookup");
            const craw::RgbImage image = clip.reader().thumbnailRgb();
            check(image.width == (embedded && rgb ? 60u : 0u), "RGB thumbnail lookup");
            for (size_t y = 0; y < image.height; ++y)
                for (size_t x = 0; x < image.width; ++x)
                    for (size_t c = 0; c < 3; ++c)
                        check(image.rgb[3 * (y * 60 + x) + c] == cells[(2 * y + (c == 2)) * 120 + 2 * x + (c == 1)], "RGB thumbnail values");
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        status = 1;
    }
    std::error_code ec;
    fs::remove(path, ec);
    return status;
}
