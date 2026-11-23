#include "ecs_debug/stats.h"

#include <iomanip>
#include <sstream>

namespace hbg::ecs_debug {

RenderStats computeRenderStats(const StatsInput& input) {
    RenderStats stats;
    PerThreadStats& totals = stats.totals;

    totals.chunksTotal = input.culling.batches != 0 ? input.culling.batches
                                                    : input.batches.activeBatches;
    totals.chunksAnyLod = input.culling.lodBatchesTested;
    totals.chunksInstancesProcessed = input.culling.batchesPartial;
    totals.chunksFullyIn = input.culling.batchesBatchIn;
    totals.instanceTests = input.culling.instancesTested;
    totals.lodTotal = input.culling.lodBatchesTested;
    totals.lodChunksTested = input.culling.lodBatchesTested;
    totals.renderedEntityCount = input.renderedInstanceCount;
    totals.drawCommandCount = input.drawCommandCount;
    totals.drawRangeCount = input.drawRangeCount;

    stats.batchCount = input.batches.activeBatches;
    stats.bytesGpuMemoryUsed =
        input.store.usedBytes + input.store.shadowBytes + input.upload.inFlightBytes;
    stats.bytesGpuUploadedCurrent = input.upload.uploadedBytes;
    stats.bytesGpuUploadedMax = input.upload.maxFrameBytes;
    stats.uploadRangeCount = input.upload.uploadedRanges;
    stats.cameraMoveDistance = input.cameraMoveDistance;
    stats.viewCount = input.viewCount;
    stats.visibleInstances = input.visibleInstances;
    stats.culledInstances = input.culledInstances;
    stats.occludedInstances = input.occludedInstances;
    stats.extractionMs = input.extractionMs;
    stats.cullingMs = input.cullingMs != 0.0 ? input.cullingMs : input.culling.cullMs;
    stats.sortMs = input.sortMs;
    stats.uploadMs = input.uploadMs;
    stats.drawSubmitMs = input.drawSubmitMs;
    return stats;
}

namespace {

std::string formatBytes(const std::uint64_t bytes) {
    std::ostringstream out;
    if (bytes < 1024ull) {
        out << bytes << " B";
    } else if (bytes < 1024ull * 1024ull) {
        out << std::fixed << std::setprecision(1)
            << static_cast<double>(bytes) / 1024.0 << " KiB";
    } else if (bytes < 1024ull * 1024ull * 1024ull) {
        out << std::fixed << std::setprecision(1)
            << static_cast<double>(bytes) / (1024.0 * 1024.0) << " MiB";
    } else {
        out << std::fixed << std::setprecision(2)
            << static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0) << " GiB";
    }
    return out.str();
}

} // namespace

std::string formatRenderStats(const RenderStats& stats) {
    const PerThreadStats& totals = stats.totals;
    std::ostringstream out;
    out << "Culling: chunks=" << totals.chunksTotal
        << " any_lod=" << totals.chunksAnyLod
        << " full_in=" << totals.chunksFullyIn
        << " partial=" << totals.chunksInstancesProcessed
        << " tests=" << totals.instanceTests << '\n'
        << "LOD: total=" << totals.lodTotal
        << " no_req=" << totals.lodNoRequirements
        << " tested=" << totals.lodChunksTested
        << " changed=" << totals.lodChanged << '\n'
        << "Camera move: " << std::fixed << std::setprecision(3)
        << stats.cameraMoveDistance << " m\n"
        << "Batches: " << stats.batchCount
        << "  Rendered: " << totals.renderedEntityCount << '\n'
        << "Visible/culled/occluded: " << stats.visibleInstances << '/'
        << stats.culledInstances << '/' << stats.occludedInstances << '\n'
        << "Draw: commands=" << totals.drawCommandCount
        << " ranges=" << totals.drawRangeCount
        << "  Upload ranges=" << stats.uploadRangeCount << '\n'
        << "GPU: used=" << formatBytes(stats.bytesGpuMemoryUsed)
        << " uploaded=" << formatBytes(stats.bytesGpuUploadedCurrent)
        << " max_uploaded=" << formatBytes(stats.bytesGpuUploadedMax) << '\n'
        << "Timings: extraction=" << std::fixed << std::setprecision(3)
        << stats.extractionMs << " culling=" << stats.cullingMs
        << " sort=" << stats.sortMs << " upload=" << stats.uploadMs
        << " draw=" << stats.drawSubmitMs << " ms";
    return out.str();
}

std::string formatRenderStatsCsv(const RenderStats& stats) {
    const PerThreadStats& totals = stats.totals;
    std::ostringstream out;
    out << "chunks_total=" << totals.chunksTotal
        << " chunks_any_lod=" << totals.chunksAnyLod
        << " chunks_instances_processed=" << totals.chunksInstancesProcessed
        << " chunks_fully_in=" << totals.chunksFullyIn
        << " instance_tests=" << totals.instanceTests
        << " lod_total=" << totals.lodTotal
        << " lod_no_requirements=" << totals.lodNoRequirements
        << " lod_changed=" << totals.lodChanged
        << " lod_chunks_tested=" << totals.lodChunksTested
        << " batches=" << stats.batchCount
        << " rendered_instances=" << totals.renderedEntityCount
        << " draw_commands=" << totals.drawCommandCount
        << " draw_ranges=" << totals.drawRangeCount
        << " gpu_memory_used=" << stats.bytesGpuMemoryUsed
        << " gpu_memory_uploaded=" << stats.bytesGpuUploadedCurrent
        << " gpu_memory_uploaded_max=" << stats.bytesGpuUploadedMax
        << " upload_ranges=" << stats.uploadRangeCount
        << " visible=" << stats.visibleInstances
        << " culled=" << stats.culledInstances
        << " occluded=" << stats.occludedInstances
        << " extraction_ms=" << std::fixed << std::setprecision(3) << stats.extractionMs
        << " culling_ms=" << stats.cullingMs
        << " sort_ms=" << stats.sortMs
        << " upload_ms=" << stats.uploadMs
        << " draw_submit_ms=" << stats.drawSubmitMs;
    return out.str();
}

} // namespace hbg::ecs_debug
