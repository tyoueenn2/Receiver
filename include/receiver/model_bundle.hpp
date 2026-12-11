#pragma once
#include "backend.hpp"
#include <filesystem>

namespace receiver {
struct ModelVariant {
    std::filesystem::path path;
    int input_size = 0;
};
struct ModelBundle {
    std::filesystem::path directory;
    std::string name;
    ModelVariant onnx;
    std::vector<ModelVariant> engines;
    std::filesystem::path weights;
    const ModelVariant& preferred() const { return engines.empty() ? onnx : engines.back(); }
    const ModelVariant* find(const std::filesystem::path&) const;
};
struct ModelImport {
    std::filesystem::path source, existing_engine, existing_bundle;
    std::filesystem::path library = "models";
    std::string python, omni_source;
    int input_size = 320;
    bool build_engine = false;
};
std::optional<ModelBundle> read_model_bundle(const std::filesystem::path& directory);
std::optional<ModelBundle> bundle_for_model(const std::filesystem::path& path);
ModelBundle import_model_bundle(const ModelImport&, const BackendProgress& = {}, const BackendCancel& = {});
} // namespace receiver
