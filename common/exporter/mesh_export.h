#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace oc {

    struct ExportVec3 {
        float x;
        float y;
        float z;
    };

    struct ExportVec2 {
        float u;
        float v;
    };

    struct ExportSubmesh {
        std::vector<ExportVec3> vertices;
        std::vector<ExportVec3> normals;
        std::vector<ExportVec2> uvs;
        std::vector<uint8_t> vertexRgb; // optional RGB triples (3 * vertices.size())
        std::vector<uint8_t> textureBytes;
        std::string textureMime; // "image/png" or "image/jpeg"
    };

    struct ExportMeshStats {
        int vertexCount;
        int triangleCount;
        int submeshCount;
        int textureCount;
        float minX, minY, minZ;
        float maxX, maxY, maxZ;
        float sizeX, sizeY, sizeZ;
        float surfaceAreaSqM;

        ExportMeshStats()
            : vertexCount(0),
              triangleCount(0),
              submeshCount(0),
              textureCount(0),
              minX(0.0f), minY(0.0f), minZ(0.0f),
              maxX(0.0f), maxY(0.0f), maxZ(0.0f),
              sizeX(0.0f), sizeY(0.0f), sizeZ(0.0f),
              surfaceAreaSqM(0.0f) {}
    };

    namespace export_detail {
        inline ExportVec3 FaceNormal(const ExportVec3& a, const ExportVec3& b, const ExportVec3& c) {
            const float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
            const float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
            const float nx = uy * vz - uz * vy;
            const float ny = uz * vx - ux * vz;
            const float nz = ux * vy - uy * vx;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (!std::isfinite(len) || len <= 1e-12f) {
                return {0.0f, 1.0f, 0.0f};
            }
            return {nx / len, ny / len, nz / len};
        }

        inline float TriangleArea(const ExportVec3& a, const ExportVec3& b, const ExportVec3& c) {
            const float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
            const float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
            const float cx = uy * vz - uz * vy;
            const float cy = uz * vx - ux * vz;
            const float cz = ux * vy - uy * vx;
            const float area = 0.5f * std::sqrt(cx * cx + cy * cy + cz * cz);
            return std::isfinite(area) ? area : 0.0f;
        }

        inline void AppendU32LE(std::vector<uint8_t>& buf, uint32_t v) {
            buf.push_back(static_cast<uint8_t>(v & 0xFFu));
            buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
            buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
            buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
        }

        inline void AppendF32LE(std::vector<uint8_t>& buf, float v) {
            uint32_t bits = 0;
            const float safe = std::isfinite(v) ? v : 0.0f;
            std::memcpy(&bits, &safe, sizeof(uint32_t));
            AppendU32LE(buf, bits);
        }

        inline void PadTo4(std::vector<uint8_t>& buf, uint8_t padByte) {
            while ((buf.size() & 3u) != 0u) {
                buf.push_back(padByte);
            }
        }

        inline std::string FormatFloat(float v) {
            std::ostringstream oss;
            oss << std::setprecision(7) << (std::isfinite(v) ? v : 0.0f);
            return oss.str();
        }
    }

    inline ExportMeshStats ComputeExportMeshStats(const std::vector<ExportSubmesh>& submeshes) {
        ExportMeshStats stats;
        bool hasAny = false;
        for (size_t s = 0; s < submeshes.size(); ++s) {
            const ExportSubmesh& sm = submeshes[s];
            const size_t nVerts = (sm.vertices.size() / 3u) * 3u;
            if (nVerts == 0) continue;
            ++stats.submeshCount;
            if (!sm.textureBytes.empty()) ++stats.textureCount;
            stats.vertexCount += static_cast<int>(nVerts);
            stats.triangleCount += static_cast<int>(nVerts / 3u);

            for (size_t i = 0; i < nVerts; i += 3u) {
                const ExportVec3& a = sm.vertices[i + 0];
                const ExportVec3& b = sm.vertices[i + 1];
                const ExportVec3& c = sm.vertices[i + 2];
                stats.surfaceAreaSqM += export_detail::TriangleArea(a, b, c);
                const ExportVec3 pts[3] = {a, b, c};
                for (int k = 0; k < 3; ++k) {
                    const ExportVec3& p = pts[k];
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) continue;
                    if (!hasAny) {
                        stats.minX = stats.maxX = p.x;
                        stats.minY = stats.maxY = p.y;
                        stats.minZ = stats.maxZ = p.z;
                        hasAny = true;
                    } else {
                        stats.minX = std::min(stats.minX, p.x);
                        stats.minY = std::min(stats.minY, p.y);
                        stats.minZ = std::min(stats.minZ, p.z);
                        stats.maxX = std::max(stats.maxX, p.x);
                        stats.maxY = std::max(stats.maxY, p.y);
                        stats.maxZ = std::max(stats.maxZ, p.z);
                    }
                }
            }
        }
        if (hasAny) {
            stats.sizeX = stats.maxX - stats.minX;
            stats.sizeY = stats.maxY - stats.minY;
            stats.sizeZ = stats.maxZ - stats.minZ;
        }
        return stats;
    }

    // Exports a watertight-ready Binary STL file. scaleFactor=1000.0f outputs millimeters (3D print),
    // scaleFactor=1.0f outputs meters (CAD).
    inline bool WriteBinaryStl(const std::vector<ExportSubmesh>& submeshes,
                               const std::string& outPath,
                               float scaleFactor = 1000.0f) {
        if (outPath.empty()) return false;
        uint32_t triCount = 0;
        for (size_t s = 0; s < submeshes.size(); ++s) {
            const ExportSubmesh& sm = submeshes[s];
            const size_t nVerts = (sm.vertices.size() / 3u) * 3u;
            for (size_t i = 0; i < nVerts; i += 3u) {
                const ExportVec3& a = sm.vertices[i + 0];
                const ExportVec3& b = sm.vertices[i + 1];
                const ExportVec3& c = sm.vertices[i + 2];
                if (export_detail::TriangleArea(a, b, c) > 1e-12f) {
                    ++triCount;
                }
            }
        }
        if (triCount == 0) return false;

        FILE* fp = std::fopen(outPath.c_str(), "wb");
        if (!fp) return false;

        uint8_t header[80];
        std::memset(header, 0, sizeof(header));
        const char* label = (scaleFactor > 10.0f)
                                ? "3D Live Scanner v3.4 Binary STL (mm)"
                                : "3D Live Scanner v3.4 Binary STL (m)";
        std::memcpy(header, label, std::strlen(label));
        bool ok = (std::fwrite(header, 1, 80, fp) == 80);

        uint8_t countBuf[4] = {
            static_cast<uint8_t>(triCount & 0xFFu),
            static_cast<uint8_t>((triCount >> 8) & 0xFFu),
            static_cast<uint8_t>((triCount >> 16) & 0xFFu),
            static_cast<uint8_t>((triCount >> 24) & 0xFFu)
        };
        ok = ok && (std::fwrite(countBuf, 1, 4, fp) == 4);

        std::vector<uint8_t> rec;
        rec.reserve(50);
        for (size_t s = 0; s < submeshes.size() && ok; ++s) {
            const ExportSubmesh& sm = submeshes[s];
            const size_t nVerts = (sm.vertices.size() / 3u) * 3u;
            for (size_t i = 0; i < nVerts && ok; i += 3u) {
                const ExportVec3& a = sm.vertices[i + 0];
                const ExportVec3& b = sm.vertices[i + 1];
                const ExportVec3& c = sm.vertices[i + 2];
                if (export_detail::TriangleArea(a, b, c) <= 1e-12f) continue;

                const ExportVec3 n = export_detail::FaceNormal(a, b, c);
                rec.clear();
                export_detail::AppendF32LE(rec, n.x);
                export_detail::AppendF32LE(rec, n.y);
                export_detail::AppendF32LE(rec, n.z);

                export_detail::AppendF32LE(rec, a.x * scaleFactor);
                export_detail::AppendF32LE(rec, a.y * scaleFactor);
                export_detail::AppendF32LE(rec, a.z * scaleFactor);

                export_detail::AppendF32LE(rec, b.x * scaleFactor);
                export_detail::AppendF32LE(rec, b.y * scaleFactor);
                export_detail::AppendF32LE(rec, b.z * scaleFactor);

                export_detail::AppendF32LE(rec, c.x * scaleFactor);
                export_detail::AppendF32LE(rec, c.y * scaleFactor);
                export_detail::AppendF32LE(rec, c.z * scaleFactor);

                rec.push_back(0);
                rec.push_back(0);
                ok = (std::fwrite(rec.data(), 1, 50, fp) == 50);
            }
        }
        std::fclose(fp);
        return ok;
    }

    // Exports an ASCII PLY mesh with positions, vertex normals, and per-vertex RGB colors.
    inline bool WriteColoredPlyMesh(const std::vector<ExportSubmesh>& submeshes,
                                    const std::string& outPath) {
        if (outPath.empty()) return false;
        const ExportMeshStats stats = ComputeExportMeshStats(submeshes);
        if (stats.triangleCount == 0 || stats.vertexCount == 0) return false;

        FILE* fp = std::fopen(outPath.c_str(), "w");
        if (!fp) return false;

        std::fprintf(fp, "ply\n");
        std::fprintf(fp, "format ascii 1.0\n");
        std::fprintf(fp, "comment 3D Live Scanner v3.4\n");
        std::fprintf(fp, "element vertex %d\n", stats.vertexCount);
        std::fprintf(fp, "property float x\n");
        std::fprintf(fp, "property float y\n");
        std::fprintf(fp, "property float z\n");
        std::fprintf(fp, "property float nx\n");
        std::fprintf(fp, "property float ny\n");
        std::fprintf(fp, "property float nz\n");
        std::fprintf(fp, "property uchar red\n");
        std::fprintf(fp, "property uchar green\n");
        std::fprintf(fp, "property uchar blue\n");
        std::fprintf(fp, "element face %d\n", stats.triangleCount);
        std::fprintf(fp, "property list uchar uint vertex_indices\n");
        std::fprintf(fp, "end_header\n");

        for (size_t s = 0; s < submeshes.size(); ++s) {
            const ExportSubmesh& sm = submeshes[s];
            const size_t nVerts = (sm.vertices.size() / 3u) * 3u;
            const bool hasNormals = (sm.normals.size() >= nVerts);
            const bool hasRgb = (sm.vertexRgb.size() >= nVerts * 3u);
            for (size_t i = 0; i < nVerts; i += 3u) {
                const ExportVec3 fn = export_detail::FaceNormal(
                    sm.vertices[i + 0], sm.vertices[i + 1], sm.vertices[i + 2]);
                for (size_t k = 0; k < 3u; ++k) {
                    const size_t idx = i + k;
                    const ExportVec3& p = sm.vertices[idx];
                    const ExportVec3 n = hasNormals ? sm.normals[idx] : fn;
                    const unsigned int r = hasRgb ? sm.vertexRgb[idx * 3u + 0] : 200u;
                    const unsigned int g = hasRgb ? sm.vertexRgb[idx * 3u + 1] : 200u;
                    const unsigned int b = hasRgb ? sm.vertexRgb[idx * 3u + 2] : 200u;
                    std::fprintf(fp, "%.6f %.6f %.6f %.6f %.6f %.6f %u %u %u\n",
                                 p.x, p.y, p.z, n.x, n.y, n.z, r, g, b);
                }
            }
        }

        for (int t = 0; t < stats.triangleCount; ++t) {
            const int base = t * 3;
            std::fprintf(fp, "3 %d %d %d\n", base, base + 1, base + 2);
        }

        const bool ok = (std::ferror(fp) == 0);
        std::fclose(fp);
        return ok;
    }

    // Exports a spec-compliant glTF 2.0 Binary (.glb) file with embedded PNG/JPEG textures,
    // PBR matte material defaults, normals, UVs, and exact accessor min/max bounds.
    inline bool WriteGlb(const std::vector<ExportSubmesh>& submeshes,
                         const std::string& outPath) {
        if (outPath.empty()) return false;

        struct PrimitiveMeta {
            int posAccessor;
            int normAccessor;
            int uvAccessor;
            int materialIndex;
        };
        struct BufferViewMeta {
            size_t offset;
            size_t length;
            int target; // 34962 = ARRAY_BUFFER, 0 = none
        };
        struct AccessorMeta {
            int bufferView;
            int componentType; // 5126 = FLOAT
            size_t count;
            const char* type;
            bool hasBounds;
            ExportVec3 minB;
            ExportVec3 maxB;
        };
        struct ImageMeta {
            int bufferView;
            std::string mime;
        };
        struct MaterialMeta {
            int textureIndex; // -1 if untextured
        };

        std::vector<uint8_t> bin;
        std::vector<BufferViewMeta> views;
        std::vector<AccessorMeta> accessors;
        std::vector<ImageMeta> images;
        std::vector<MaterialMeta> materials;
        std::vector<PrimitiveMeta> primitives;

        for (size_t s = 0; s < submeshes.size(); ++s) {
            const ExportSubmesh& sm = submeshes[s];
            const size_t nVerts = (sm.vertices.size() / 3u) * 3u;
            if (nVerts == 0) continue;

            // Compute exact bounds and fallback normals.
            ExportVec3 minB = sm.vertices[0];
            ExportVec3 maxB = sm.vertices[0];
            for (size_t i = 0; i < nVerts; ++i) {
                const ExportVec3& p = sm.vertices[i];
                minB.x = std::min(minB.x, p.x);
                minB.y = std::min(minB.y, p.y);
                minB.z = std::min(minB.z, p.z);
                maxB.x = std::max(maxB.x, p.x);
                maxB.y = std::max(maxB.y, p.y);
                maxB.z = std::max(maxB.z, p.z);
            }

            // 1. POSITION buffer view + accessor.
            export_detail::PadTo4(bin, 0);
            const size_t posOff = bin.size();
            for (size_t i = 0; i < nVerts; ++i) {
                export_detail::AppendF32LE(bin, sm.vertices[i].x);
                export_detail::AppendF32LE(bin, sm.vertices[i].y);
                export_detail::AppendF32LE(bin, sm.vertices[i].z);
            }
            const int posView = static_cast<int>(views.size());
            views.push_back({posOff, nVerts * 12u, 34962});
            const int posAcc = static_cast<int>(accessors.size());
            accessors.push_back({posView, 5126, nVerts, "VEC3", true, minB, maxB});

            // 2. NORMAL buffer view + accessor.
            export_detail::PadTo4(bin, 0);
            const size_t normOff = bin.size();
            const bool hasNormals = (sm.normals.size() >= nVerts);
            for (size_t i = 0; i < nVerts; i += 3u) {
                const ExportVec3 fn = export_detail::FaceNormal(
                    sm.vertices[i + 0], sm.vertices[i + 1], sm.vertices[i + 2]);
                for (size_t k = 0; k < 3u; ++k) {
                    const ExportVec3 n = hasNormals ? sm.normals[i + k] : fn;
                    const float nLen = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                    if (std::isfinite(nLen) && nLen > 1e-6f) {
                        export_detail::AppendF32LE(bin, n.x / nLen);
                        export_detail::AppendF32LE(bin, n.y / nLen);
                        export_detail::AppendF32LE(bin, n.z / nLen);
                    } else {
                        export_detail::AppendF32LE(bin, fn.x);
                        export_detail::AppendF32LE(bin, fn.y);
                        export_detail::AppendF32LE(bin, fn.z);
                    }
                }
            }
            const int normView = static_cast<int>(views.size());
            views.push_back({normOff, nVerts * 12u, 34962});
            const int normAcc = static_cast<int>(accessors.size());
            accessors.push_back({normView, 5126, nVerts, "VEC3", false, {0, 0, 0}, {0, 0, 0}});

            // 3. Optional TEXCOORD_0 buffer view + accessor (glTF V=0 is top, OBJ V=0 is bottom).
            int uvAcc = -1;
            const bool hasUv = (sm.uvs.size() >= nVerts);
            if (hasUv) {
                export_detail::PadTo4(bin, 0);
                const size_t uvOff = bin.size();
                for (size_t i = 0; i < nVerts; ++i) {
                    export_detail::AppendF32LE(bin, sm.uvs[i].u);
                    export_detail::AppendF32LE(bin, 1.0f - sm.uvs[i].v);
                }
                const int uvView = static_cast<int>(views.size());
                views.push_back({uvOff, nVerts * 8u, 34962});
                uvAcc = static_cast<int>(accessors.size());
                accessors.push_back({uvView, 5126, nVerts, "VEC2", false, {0, 0, 0}, {0, 0, 0}});
            }

            // 4. Optional embedded texture image + material.
            int texIdx = -1;
            if (hasUv && !sm.textureBytes.empty() && !sm.textureMime.empty()) {
                export_detail::PadTo4(bin, 0);
                const size_t imgOff = bin.size();
                bin.insert(bin.end(), sm.textureBytes.begin(), sm.textureBytes.end());
                const int imgView = static_cast<int>(views.size());
                views.push_back({imgOff, sm.textureBytes.size(), 0});
                texIdx = static_cast<int>(images.size());
                images.push_back({imgView, sm.textureMime});
            }
            const int matIdx = static_cast<int>(materials.size());
            materials.push_back({texIdx});

            primitives.push_back({posAcc, normAcc, uvAcc, matIdx});
        }

        if (primitives.empty()) return false;
        export_detail::PadTo4(bin, 0);

        // Build glTF 2.0 JSON chunk.
        std::ostringstream js;
        js << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"3D Live Scanner 3.4\"},";
        js << "\"scene\":0,\"scenes\":[{\"nodes\":[0]}],";
        js << "\"nodes\":[{\"mesh\":0,\"name\":\"Scan\"}],";

        // Meshes
        js << "\"meshes\":[{\"name\":\"Scan\",\"primitives\":[";
        for (size_t i = 0; i < primitives.size(); ++i) {
            if (i > 0) js << ",";
            const PrimitiveMeta& p = primitives[i];
            js << "{\"attributes\":{\"POSITION\":" << p.posAccessor
               << ",\"NORMAL\":" << p.normAccessor;
            if (p.uvAccessor >= 0) {
                js << ",\"TEXCOORD_0\":" << p.uvAccessor;
            }
            js << "},\"material\":" << p.materialIndex << "}";
        }
        js << "]}],";

        // Materials
        js << "\"materials\":[";
        for (size_t i = 0; i < materials.size(); ++i) {
            if (i > 0) js << ",";
            const MaterialMeta& m = materials[i];
            js << "{\"pbrMetallicRoughness\":{";
            if (m.textureIndex >= 0) {
                js << "\"baseColorTexture\":{\"index\":" << m.textureIndex << "},";
            } else {
                js << "\"baseColorFactor\":[0.82,0.84,0.86,1.0],";
            }
            js << "\"metallicFactor\":0.0,\"roughnessFactor\":0.85},\"doubleSided\":true}";
        }
        js << "],";

        // Textures & Images & Samplers (if any)
        if (!images.empty()) {
            js << "\"samplers\":[{\"magFilter\":9729,\"minFilter\":9987,\"wrapS\":33071,\"wrapT\":33071}],";
            js << "\"images\":[";
            for (size_t i = 0; i < images.size(); ++i) {
                if (i > 0) js << ",";
                js << "{\"bufferView\":" << images[i].bufferView
                   << ",\"mimeType\":\"" << images[i].mime << "\"}";
            }
            js << "],";
            js << "\"textures\":[";
            for (size_t i = 0; i < images.size(); ++i) {
                if (i > 0) js << ",";
                js << "{\"sampler\":0,\"source\":" << i << "}";
            }
            js << "],";
        }

        // Accessors
        js << "\"accessors\":[";
        for (size_t i = 0; i < accessors.size(); ++i) {
            if (i > 0) js << ",";
            const AccessorMeta& a = accessors[i];
            js << "{\"bufferView\":" << a.bufferView
               << ",\"componentType\":" << a.componentType
               << ",\"count\":" << a.count
               << ",\"type\":\"" << a.type << "\"";
            if (a.hasBounds) {
                js << ",\"min\":["
                   << export_detail::FormatFloat(a.minB.x) << ","
                   << export_detail::FormatFloat(a.minB.y) << ","
                   << export_detail::FormatFloat(a.minB.z) << "]"
                   << ",\"max\":["
                   << export_detail::FormatFloat(a.maxB.x) << ","
                   << export_detail::FormatFloat(a.maxB.y) << ","
                   << export_detail::FormatFloat(a.maxB.z) << "]";
            }
            js << "}";
        }
        js << "],";

        // BufferViews
        js << "\"bufferViews\":[";
        for (size_t i = 0; i < views.size(); ++i) {
            if (i > 0) js << ",";
            const BufferViewMeta& bv = views[i];
            js << "{\"buffer\":0,\"byteOffset\":" << bv.offset
               << ",\"byteLength\":" << bv.length;
            if (bv.target != 0) {
                js << ",\"target\":" << bv.target;
            }
            js << "}";
        }
        js << "],";

        // Buffers
        js << "\"buffers\":[{\"byteLength\":" << bin.size() << "}]}";

        const std::string jsonStr = js.str();
        std::vector<uint8_t> jsonBuf(jsonStr.begin(), jsonStr.end());
        export_detail::PadTo4(jsonBuf, 0x20u);

        const uint32_t jsonLen = static_cast<uint32_t>(jsonBuf.size());
        const uint32_t binLen = static_cast<uint32_t>(bin.size());
        const uint32_t totalLen = 12u + 8u + jsonLen + 8u + binLen;

        FILE* fp = std::fopen(outPath.c_str(), "wb");
        if (!fp) return false;

        std::vector<uint8_t> header;
        header.reserve(20);
        export_detail::AppendU32LE(header, 0x46546C67u); // "glTF"
        export_detail::AppendU32LE(header, 2u);          // version 2
        export_detail::AppendU32LE(header, totalLen);
        export_detail::AppendU32LE(header, jsonLen);
        export_detail::AppendU32LE(header, 0x4E4F534Au); // "JSON"

        std::vector<uint8_t> binHeader;
        binHeader.reserve(8);
        export_detail::AppendU32LE(binHeader, binLen);
        binHeader.push_back(0x42u); // "BIN\0"
        binHeader.push_back(0x49u);
        binHeader.push_back(0x4Eu);
        binHeader.push_back(0x00u);

        const bool ok = (std::fwrite(header.data(), 1, header.size(), fp) == header.size()) &&
                        (std::fwrite(jsonBuf.data(), 1, jsonBuf.size(), fp) == jsonBuf.size()) &&
                        (std::fwrite(binHeader.data(), 1, binHeader.size(), fp) == binHeader.size()) &&
                        (bin.empty() || std::fwrite(bin.data(), 1, bin.size(), fp) == bin.size());
        std::fclose(fp);
        return ok;
    }

}
