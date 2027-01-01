#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../../common/exporter/mesh_export.h"

namespace {

    uint32_t ReadU32LE(const uint8_t* p) {
        return static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    }

    float ReadF32LE(const uint8_t* p) {
        const uint32_t bits = ReadU32LE(p);
        float v = 0.0f;
        std::memcpy(&v, &bits, sizeof(float));
        return v;
    }

    std::vector<uint8_t> ReadFile(const std::string& path) {
        std::vector<uint8_t> data;
        FILE* fp = std::fopen(path.c_str(), "rb");
        assert(fp != nullptr);
        std::fseek(fp, 0, SEEK_END);
        const long len = std::ftell(fp);
        std::fseek(fp, 0, SEEK_SET);
        assert(len > 0);
        data.resize(static_cast<size_t>(len));
        const size_t n = std::fread(data.data(), 1, data.size(), fp);
        std::fclose(fp);
        assert(n == data.size());
        return data;
    }

    void AddQuad(oc::ExportSubmesh& sm,
                 oc::ExportVec3 a, oc::ExportVec3 b, oc::ExportVec3 c, oc::ExportVec3 d,
                 uint8_t r, uint8_t g, uint8_t bl) {
        const oc::ExportVec3 tris[6] = {a, b, c, a, c, d};
        const oc::ExportVec2 uvs[6] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
        for (int i = 0; i < 6; ++i) {
            sm.vertices.push_back(tris[i]);
            sm.uvs.push_back(uvs[i]);
            sm.vertexRgb.push_back(r);
            sm.vertexRgb.push_back(g);
            sm.vertexRgb.push_back(bl);
        }
    }

    std::vector<oc::ExportSubmesh> MakeTestCube() {
        oc::ExportSubmesh sm1;
        // 1m x 1m x 1m cube split across 2 submeshes
        AddQuad(sm1, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}, 220, 40, 40);
        AddQuad(sm1, {1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {1, 1, 0}, 40, 220, 40);
        AddQuad(sm1, {0, 1, 1}, {1, 1, 1}, {1, 1, 0}, {0, 1, 0}, 40, 40, 220);
        // Fake minimal PNG signature payload to verify GLB embedded texture bytes
        sm1.textureBytes = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x01, 0x02};
        sm1.textureMime = "image/png";

        oc::ExportSubmesh sm2;
        AddQuad(sm2, {0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}, 220, 220, 40);
        AddQuad(sm2, {1, 0, 1}, {1, 0, 0}, {1, 1, 0}, {1, 1, 1}, 40, 220, 220);
        AddQuad(sm2, {0, 0, 0}, {0, 0, 1}, {0, 1, 1}, {0, 1, 0}, 220, 40, 220);

        return {sm1, sm2};
    }

}

int main() {
    const std::vector<oc::ExportSubmesh> cube = MakeTestCube();

    // 1. Stats check
    const oc::ExportMeshStats stats = oc::ComputeExportMeshStats(cube);
    assert(stats.submeshCount == 2);
    assert(stats.triangleCount == 12);
    assert(stats.vertexCount == 36);
    assert(stats.textureCount == 1);
    assert(std::fabs(stats.sizeX - 1.0f) < 1e-5f);
    assert(std::fabs(stats.sizeY - 1.0f) < 1e-5f);
    assert(std::fabs(stats.sizeZ - 1.0f) < 1e-5f);
    assert(std::fabs(stats.surfaceAreaSqM - 6.0f) < 1e-4f);

    // 2. Binary STL (mm)
    const std::string stlPath = "/tmp/test_cube_mm.stl";
    assert(oc::WriteBinaryStl(cube, stlPath, 1000.0f));
    const std::vector<uint8_t> stlBytes = ReadFile(stlPath);
    assert(stlBytes.size() == 84u + 12u * 50u);
    assert(ReadU32LE(stlBytes.data() + 80) == 12u);
    // Verify coordinates are scaled to [0, 1000] mm
    float maxCoord = 0.0f;
    for (uint32_t t = 0; t < 12u; ++t) {
        const size_t base = 84u + t * 50u + 12u; // skip normal
        for (int k = 0; k < 9; ++k) {
            maxCoord = std::max(maxCoord, std::fabs(ReadF32LE(stlBytes.data() + base + k * 4u)));
        }
    }
    assert(std::fabs(maxCoord - 1000.0f) < 1e-2f);

    // 3. Binary STL (m)
    const std::string stlMPath = "/tmp/test_cube_m.stl";
    assert(oc::WriteBinaryStl(cube, stlMPath, 1.0f));
    const std::vector<uint8_t> stlMBytes = ReadFile(stlMPath);
    assert(stlMBytes.size() == 84u + 12u * 50u);

    // 4. Colored PLY mesh
    const std::string plyPath = "/tmp/test_cube.ply";
    assert(oc::WriteColoredPlyMesh(cube, plyPath));
    const std::vector<uint8_t> plyBytes = ReadFile(plyPath);
    const std::string plyStr(reinterpret_cast<const char*>(plyBytes.data()), plyBytes.size());
    assert(plyStr.find("element vertex 36\n") != std::string::npos);
    assert(plyStr.find("element face 12\n") != std::string::npos);
    assert(plyStr.find("3 0 1 2\n") != std::string::npos);

    // 5. glTF 2.0 Binary (GLB)
    const std::string glbPath = "/tmp/test_cube.glb";
    assert(oc::WriteGlb(cube, glbPath));
    const std::vector<uint8_t> glb = ReadFile(glbPath);
    assert(glb.size() > 28u);
    assert(ReadU32LE(glb.data() + 0) == 0x46546C67u); // "glTF"
    assert(ReadU32LE(glb.data() + 4) == 2u);          // version 2
    assert(ReadU32LE(glb.data() + 8) == static_cast<uint32_t>(glb.size()));
    const uint32_t jsonLen = ReadU32LE(glb.data() + 12);
    assert((jsonLen & 3u) == 0u);
    assert(ReadU32LE(glb.data() + 16) == 0x4E4F534Au); // "JSON"
    const std::string json(reinterpret_cast<const char*>(glb.data() + 20), jsonLen);
    assert(json.find("\"version\":\"2.0\"") != std::string::npos);
    assert(json.find("\"mimeType\":\"image/png\"") != std::string::npos);
    assert(json.find("\"TEXCOORD_0\"") != std::string::npos);
    const size_t binHdrOff = 20u + jsonLen;
    assert(binHdrOff + 8u <= glb.size());
    const uint32_t binLen = ReadU32LE(glb.data() + binHdrOff);
    assert((binLen & 3u) == 0u);
    assert(ReadU32LE(glb.data() + binHdrOff + 4u) == 0x004E4942u); // "BIN\0"
    assert(binHdrOff + 8u + binLen == glb.size());

    std::remove(stlPath.c_str());
    std::remove(stlMPath.c_str());
    std::remove(plyPath.c_str());
    std::remove(glbPath.c_str());
    std::printf("mesh_export_test: stats=%d tris %.2fm^2, STL/PLY/GLB OK\n",
                stats.triangleCount, stats.surfaceAreaSqM);
    std::printf("mesh_export_test: ALL PASSED\n");
    return 0;
}
