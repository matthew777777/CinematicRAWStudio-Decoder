// SPDX-License-Identifier: Apache-2.0
// THMB previews: embedded picture first, rendered frame otherwise.
#include "common/Clip.h"
#include "Crc32c.h"

#include <craw/Preview.h>

#include <cstdio>
#include <cstdlib>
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
        // Colour: a warm-lit grey card must come out grey, blown areas white,
        // and a red patch red, for every CFA and orientation.
        for (int cfa = 0; cfa < 5; ++cfa) {
            static const int colour[5][4] = {{0, 1, 1, 2}, {1, 0, 2, 1}, {1, 2, 0, 1}, {2, 1, 1, 0}, {0, 1, 2, 3}};
            craw::PreviewDesc d;
            d.width = 400;
            d.height = 200;
            d.cfa = cfa;
            d.black = {64, 64, 64, 64};
            d.white = 1023;
            d.neutral = {0.5, 1, 0.8};
            d.maxEdge = 50;
            std::vector<uint16_t> raw(400 * 200);
            for (int y = 0; y < 200; ++y)
                for (int x = 0; x < 400; ++x) {
                    const int c = colour[cfa][(y & 1) * 2 + (x & 1)];
                    const double lit = c == 3 ? 0 : d.neutral[c] * 400;
                    const double v = x < 100 ? lit : x < 200 ? (c == 0 ? lit : lit * 0.1) : x < 300 ? (c == 3 ? 0 : 2000) : 0;
                    raw[y * 400 + x] = static_cast<uint16_t>(std::min(1023.0, 64 + v));
                }
            auto im = craw::renderPreview(raw.data(), 400, d);
            check(im.width == 50 && im.height == 25, "wrong preview size");
            const auto at = [&](int x, int y, int c) { return int(im.rgb[(y * im.width + x) * 3 + c]); };
            check(std::abs(at(5, 12, 0) - at(5, 12, 1)) <= 2 && std::abs(at(5, 12, 2) - at(5, 12, 1)) <= 2, "grey is not neutral");
            check(at(18, 12, 0) > at(18, 12, 1) + 40 && at(18, 12, 0) > at(18, 12, 2) + 40, "red is not red");
            check(at(31, 12, 0) > 250 && at(31, 12, 1) > 250 && at(31, 12, 2) > 250, "highlight is not white");
            check(at(45, 12, 1) == 0, "black is not black");
            d.orientation = 90;  // left edge of the frame goes to the top
            im = craw::renderPreview(raw.data(), 400, d);
            check(im.width == 25 && im.height == 50 && at(12, 18, 0) > at(12, 18, 1) + 40 && at(12, 45, 1) == 0, "wrong rotation");
            const auto jpeg = craw::encodeJpeg(im);
            check(jpeg.size() > 600 && jpeg[0] == 0xFF && jpeg[1] == 0xD8 && jpeg[jpeg.size() - 1] == 0xD9, "bad JPEG");
        }

        std::ifstream f(fs::path(CRAW_VECTORS_DIR) / "vl_iso50_10.payload", std::ios::binary);
        const Bytes payload{std::istreambuf_iterator<char>(f), {}};
        check(!payload.empty(), "missing vectors");
        craw::PreviewImage dot{1, 1, {200, 100, 50}};
        const Bytes picture = craw::encodeJpeg(dot);
        for (int mode = 0; mode < 4; ++mode) {  // 0 none, 1 good, 2 damaged, 3 good in a crashed take
            Bytes b{'C', 'R', 'A', 'W', 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            const std::string meta = R"({"sensor":{"cfa":"GBRG","white_level":1023,"black_level":[64,64,64,64]}})";
            chunk(b, "META", {meta.begin(), meta.end()});
            const size_t thumbAt = b.size();
            if (mode) {
                Bytes t;
                le(t, 1000, 8);
                t.insert(t.end(), picture.begin(), picture.end());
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
            check(clip.reader().thumbnail().empty() != embedded, "thumbnail lookup");
            const auto jpeg = clip.previewJpeg(64);
            check((jpeg == picture) == embedded && jpeg.size() > 600, "preview fallback");
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        status = 1;
    }
    std::error_code ec;
    fs::remove(path, ec);
    return status;
}
