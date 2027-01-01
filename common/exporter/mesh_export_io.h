#pragma once

#include <string>
#include <vector>

#include <data/mesh.h>
#include <exporter/mesh_export.h>

namespace oc {

    // Format IDs matching ExportFormat.java:
    // 1 = GLB (glTF 2.0 + embedded textures)
    // 2 = Binary STL (millimeters, 3D print)
    // 3 = Binary STL (meters, CAD)
    // 4 = ASCII PLY (colored mesh)
    bool ExportModelFile(const std::string& inputPath,
                         const std::string& outputPath,
                         int format);

    ExportMeshStats ComputeLoadedMeshStats(const std::vector<Mesh>& meshes);

}
