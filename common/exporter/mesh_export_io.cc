#include <exporter/mesh_export_io.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdio>
#include <map>

#include <data/file3d.h>

namespace oc {
    namespace {
        std::string LowerExt(const std::string& path) {
            const size_t dot = path.find_last_of('.');
            if (dot == std::string::npos || dot + 1 >= path.size()) return "";
            std::string ext = path.substr(dot + 1);
            for (size_t i = 0; i < ext.size(); ++i) {
                ext[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(ext[i])));
            }
            return ext;
        }

        bool ReadBinaryFile(const std::string& path, std::vector<uint8_t>& outBytes) {
            outBytes.clear();
            if (path.empty()) return false;
            FILE* fp = std::fopen(path.c_str(), "rb");
            if (!fp) return false;
            std::fseek(fp, 0, SEEK_END);
            const long len = std::ftell(fp);
            std::fseek(fp, 0, SEEK_SET);
            if (len <= 0 || len > 64L * 1024L * 1024L) {
                std::fclose(fp);
                return false;
            }
            outBytes.resize(static_cast<size_t>(len));
            const size_t read = std::fread(outBytes.data(), 1, static_cast<size_t>(len), fp);
            std::fclose(fp);
            if (read != static_cast<size_t>(len)) {
                outBytes.clear();
                return false;
            }
            return true;
        }

        void SampleImageRgb(Image* img, float u, float v, uint8_t& r, uint8_t& g, uint8_t& b) {
            if (!img || !img->GetData() || img->GetWidth() <= 0 || img->GetHeight() <= 0) {
                r = g = b = 200;
                return;
            }
            const float cu = std::max(0.0f, std::min(1.0f, u));
            const float cv = std::max(0.0f, std::min(1.0f, 1.0f - v));
            const int x = std::max(0, std::min(img->GetWidth() - 1,
                static_cast<int>(cu * static_cast<float>(img->GetWidth() - 1) + 0.5f)));
            const int y = std::max(0, std::min(img->GetHeight() - 1,
                static_cast<int>(cv * static_cast<float>(img->GetHeight() - 1) + 0.5f)));
            const unsigned char* px = img->GetData() +
                (static_cast<size_t>(y) * static_cast<size_t>(img->GetWidth()) + static_cast<size_t>(x)) * 4u;
            r = px[0];
            g = px[1];
            b = px[2];
        }
    }

    ExportMeshStats ComputeLoadedMeshStats(const std::vector<Mesh>& meshes) {
        std::vector<ExportSubmesh> submeshes;
        submeshes.reserve(meshes.size());
        for (size_t i = 0; i < meshes.size(); ++i) {
            const Mesh& m = meshes[i];
            if (m.vertices.size() < 3) continue;
            ExportSubmesh sm;
            sm.vertices.reserve(m.vertices.size());
            for (size_t v = 0; v < m.vertices.size(); ++v) {
                sm.vertices.push_back({m.vertices[v].x, m.vertices[v].y, m.vertices[v].z});
            }
            submeshes.push_back(sm);
        }
        return ComputeExportMeshStats(submeshes);
    }

    bool ExportModelFile(const std::string& inputPath,
                         const std::string& outputPath,
                         int format) {
        if (inputPath.empty() || outputPath.empty()) return false;
        FILE* probe = std::fopen(inputPath.c_str(), "r");
        if (!probe) return false;
        std::fclose(probe);

        std::vector<Mesh> meshes;
        File3d(inputPath, false).ReadModel(INT_MAX, meshes);
        if (meshes.empty()) return false;

        std::map<std::string, std::vector<uint8_t> > textureCache;
        std::vector<ExportSubmesh> submeshes;
        submeshes.reserve(meshes.size());

        for (size_t i = 0; i < meshes.size(); ++i) {
            Mesh& m = meshes[i];
            const size_t nVerts = (m.vertices.size() / 3u) * 3u;
            if (nVerts == 0) {
                m.Destroy();
                continue;
            }
            ExportSubmesh sm;
            sm.vertices.reserve(nVerts);
            for (size_t v = 0; v < nVerts; ++v) {
                sm.vertices.push_back({m.vertices[v].x, m.vertices[v].y, m.vertices[v].z});
            }
            if (m.normals.size() >= nVerts) {
                sm.normals.reserve(nVerts);
                for (size_t v = 0; v < nVerts; ++v) {
                    sm.normals.push_back({m.normals[v].x, m.normals[v].y, m.normals[v].z});
                }
            }
            const bool hasUv = (m.uv.size() >= nVerts);
            if (hasUv) {
                sm.uvs.reserve(nVerts);
                for (size_t v = 0; v < nVerts; ++v) {
                    sm.uvs.push_back({m.uv[v].x, m.uv[v].y});
                }
            }

            if (format == 4) {
                sm.vertexRgb.resize(nVerts * 3u);
                for (size_t v = 0; v < nVerts; ++v) {
                    uint8_t r = 200, g = 200, b = 200;
                    if (m.image && hasUv && m.image->GetWidth() > 2 && m.image->GetHeight() > 2) {
                        SampleImageRgb(m.image, m.uv[v].x, m.uv[v].y, r, g, b);
                    } else if (v < m.colors.size() && m.colors[v] != 0) {
                        const glm::ivec3 c = File3d::DecodeColor(m.colors[v]);
                        r = static_cast<uint8_t>(c.r);
                        g = static_cast<uint8_t>(c.g);
                        b = static_cast<uint8_t>(c.b);
                    }
                    sm.vertexRgb[v * 3u + 0] = r;
                    sm.vertexRgb[v * 3u + 1] = g;
                    sm.vertexRgb[v * 3u + 2] = b;
                }
            }

            if (format == 1 && m.image && !m.image->GetName().empty()) {
                const std::string texPath = m.image->GetName();
                const std::string ext = LowerExt(texPath);
                if (ext == "png" || ext == "jpg" || ext == "jpeg") {
                    std::map<std::string, std::vector<uint8_t> >::const_iterator it =
                        textureCache.find(texPath);
                    if (it == textureCache.end()) {
                        std::vector<uint8_t> bytes;
                        if (ReadBinaryFile(texPath, bytes)) {
                            it = textureCache.emplace(texPath, bytes).first;
                        }
                    }
                    if (it != textureCache.end() && !it->second.empty()) {
                        sm.textureBytes = it->second;
                        sm.textureMime = (ext == "png") ? "image/png" : "image/jpeg";
                    }
                }
            }

            submeshes.push_back(sm);
            m.Destroy();
        }

        switch (format) {
            case 1:
                return WriteGlb(submeshes, outputPath);
            case 2:
                return WriteBinaryStl(submeshes, outputPath, 1000.0f);
            case 3:
                return WriteBinaryStl(submeshes, outputPath, 1.0f);
            case 4:
                return WriteColoredPlyMesh(submeshes, outputPath);
            default:
                return false;
        }
    }

}
