#include "receiver/model_bundle.hpp"
#include "receiver/model.hpp"
#include "receiver/network.hpp"
#include "receiver/preferences.hpp"
#include "python_worker.hpp"
#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace receiver {
namespace fs = std::filesystem;
using nlohmann::json;
namespace {
bool valid_size(int size) {
    return size >= 32 && size <= 1024 && size % 32 == 0;
}
std::string extension(const fs::path& path) {
    auto ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return ext;
}
fs::path sidecar(const fs::path& path) {
    auto result = path;
    result += ".json";
    return result;
}
std::string utf8_path(const fs::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}
void copy_model(const fs::path& source, const fs::path& target) {
    fs::copy_file(source, target);
    if (fs::is_regular_file(sidecar(source)))
        fs::copy_file(sidecar(source), sidecar(target));
}
fs::path safe_member(const fs::path& directory, const std::string& name, const char* ext) {
    const fs::path file(name);
    if (file.empty() || file.filename() != file || extension(file) != ext)
        throw std::runtime_error("Invalid model bundle file name");
    return directory / file;
}
void save_bundle(const ModelBundle& bundle) {
    const auto variant = [](const ModelVariant& item) {
        return json{{"file", item.path.filename().string()}, {"input_size", item.input_size}};
    };
    auto engines = json::array();
    for (const auto& item : bundle.engines)
        engines.push_back(variant(item));
    write_json_atomic({{"version", 1}, {"name", bundle.name}, {"onnx", variant(bundle.onnx)},
                       {"engines", std::move(engines)}, {"weights", bundle.weights.filename().string()}},
                      bundle.directory / "bundle.json");
}
struct ImportDirectory {
    fs::path path;
    ~ImportDirectory() {
        if (!path.empty()) {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    }
};
} // namespace

const ModelVariant* ModelBundle::find(const fs::path& path) const {
    std::error_code error;
    if (fs::equivalent(path, onnx.path, error))
        return &onnx;
    for (const auto& engine : engines)
        if (fs::equivalent(path, engine.path, error))
            return &engine;
    return nullptr;
}

std::optional<ModelBundle> read_model_bundle(const fs::path& directory) {
    const auto root = fs::absolute(directory).lexically_normal();
    if (!fs::is_regular_file(root / "bundle.json"))
        return {};
    const auto manifest = read_json_file(root / "bundle.json");
    if (manifest.at("version") != 1)
        throw std::runtime_error("Unsupported model bundle version");
    ModelBundle bundle;
    bundle.directory = root;
    bundle.name = manifest.at("name").get<std::string>();
    const auto read_variant = [&](const json& item, const char* ext) {
        auto path = safe_member(root, item.at("file").get<std::string>(), ext);
        const int size = item.value("input_size", 0);
        if (size && !valid_size(size))
            throw std::runtime_error("Invalid input size in model bundle");
        return ModelVariant{std::move(path), size};
    };
    bundle.onnx = read_variant(manifest.at("onnx"), ".onnx");
    if (bundle.name.empty() || !bundle.onnx.input_size || !fs::is_regular_file(bundle.onnx.path))
        throw std::runtime_error("The model bundle is missing its ONNX source");
    const auto& engines = manifest.at("engines");
    if (!engines.is_array() || engines.size() > 32)
        throw std::runtime_error("Invalid engine list in model bundle");
    for (const auto& entry : engines) {
        auto item = read_variant(entry, ".engine");
        if (fs::is_regular_file(item.path))
            bundle.engines.push_back(std::move(item));
    }
    if (const auto name = manifest.value("weights", ""); !name.empty())
        bundle.weights = safe_member(root, name, ".pt");
    return bundle;
}

std::optional<ModelBundle> bundle_for_model(const fs::path& path) {
    if (path.empty())
        return {};
    try {
        auto bundle = read_model_bundle(fs::absolute(path).parent_path());
        if (!bundle || !bundle->find(path))
            return {};
        return bundle;
    } catch (const std::exception&) {
        // A valid model still loads directly if the library manifest is missing or invalid.
        return {};
    }
}

ModelBundle import_model_bundle(const ModelImport& options, const BackendProgress& progress,
                               const BackendCancel& cancelled) {
    const auto report = [&](const std::string& message) { if (progress) progress(message); };
    const auto check_cancelled = [&] {
        if (cancelled && cancelled())
            throw std::runtime_error("Model import cancelled");
    };
    check_cancelled();
    if (!valid_size(options.input_size))
        throw std::runtime_error("Choose a square input size from 32 to 1024 in multiples of 32");
#ifndef RECEIVER_HAS_TENSORRT
    if (options.build_engine)
        throw std::runtime_error("Building an FP16 engine requires the TensorRT build of Receiver");
#endif
    auto prior = options.existing_bundle.empty() ? std::optional<ModelBundle>{}
                                                  : read_model_bundle(options.existing_bundle);
    if (!options.existing_bundle.empty() && (!prior || !options.build_engine))
        throw std::runtime_error("Choose a model bundle to build an FP16 variant");
    if (prior && prior->engines.size() >= 32)
        throw std::runtime_error("This model bundle already has 32 engine variants");
    if (options.build_engine && !options.existing_engine.empty())
        throw std::runtime_error("Choose to build or attach an engine");
    const auto source = prior ? prior->onnx.path : fs::absolute(options.source);
    const auto type = extension(source);
    if ((type != ".onnx" && type != ".pt") || !fs::is_regular_file(source))
        throw std::runtime_error("Choose an ONNX model or a trained .pt checkpoint");
    const auto root = prior ? prior->directory : fs::absolute(options.library / "bundles");
    fs::create_directories(root);
    const auto temporary = root / (".import-" + std::to_string(random_id()));
    if (!fs::create_directory(temporary))
        throw std::runtime_error("Cannot start model import");
    ImportDirectory staging{temporary};
    ModelBundle bundle = prior.value_or(ModelBundle{});
    Settings selected;
    selected.input_size = options.input_size;
    selected.auto_size = false;
    if (!prior) {
        bundle.directory = staging.path;
        bundle.name = utf8_path(source.stem());
        bundle.onnx = {staging.path / "model.onnx", options.input_size};
        if (type == ".pt") {
            bundle.weights = staging.path / "model.pt";
            fs::copy_file(source, bundle.weights);
            if (options.python.empty())
                throw std::runtime_error("Choose Python for FP16 checkpoint export in Model runtime settings");
            report("Exporting checkpoint to FP16 ONNX");
            const auto deadline = now_ns() + 300'000'000'000;
            PythonWorker worker(options.python, "tools/model_import_worker.py", "Model export",
                                "model-export", deadline, cancelled);
            worker.send_json({{"weights", utf8_path(bundle.weights)}, {"size", options.input_size},
                              {"omni_source", options.omni_source}}, deadline);
            const auto reply = worker.receive_json(deadline);
            if (reply.value("status", "") != "ready")
                throw worker.error(reply.value("message", "FP16 ONNX export failed"));
        } else {
            report("Importing ONNX model");
            copy_model(source, bundle.onnx.path);
        }
    }
    check_cancelled();
    selected.model = bundle.onnx.path.string();
    const auto info = inspect_model(selected);
    if (info.fixed_size && info.fixed_size != options.input_size)
        throw std::runtime_error("This ONNX model requires " + std::to_string(info.fixed_size) + " × " +
                                 std::to_string(info.fixed_size) + " input");
    fs::path new_engine;
    if (options.build_engine) {
        new_engine = staging.path / ("fp16-" + std::to_string(options.input_size) +
                                     (prior ? "-" + std::to_string(random_id()) : "") + ".engine");
        build_fp16_engine(selected, new_engine, progress);
        bundle.engines.push_back({new_engine, options.input_size});
    } else if (!options.existing_engine.empty()) {
        if (extension(options.existing_engine) != ".engine")
            throw std::runtime_error("Choose a TensorRT .engine to attach");
        new_engine = staging.path / "attached.engine";
        copy_model(options.existing_engine, new_engine);
        Settings attached = selected;
        attached.model = new_engine.string();
        const auto attached_info = inspect_model(attached);
        if (attached_info.names.empty() || (!info.names.empty() && attached_info.names != info.names))
            throw std::runtime_error("The attached engine needs class metadata matching the ONNX model");
        bundle.engines.push_back({new_engine, 0});
    }
    check_cancelled();
    if (prior) {
        const auto output = bundle.directory / new_engine.filename();
        fs::rename(new_engine, output);
        try {
            fs::rename(sidecar(new_engine), sidecar(output));
            bundle.engines.back().path = output;
            save_bundle(bundle);
        } catch (...) {
            std::error_code ignored;
            fs::remove(output, ignored);
            fs::remove(sidecar(output), ignored);
            throw;
        }
    } else {
        save_bundle(bundle);
        const auto stem = source.stem();
        auto target = root / stem;
        for (unsigned i = 2; fs::exists(target); ++i) {
            auto member = stem;
            member += "-" + std::to_string(i);
            target = root / member;
        }
        fs::rename(staging.path, target);
        staging.path.clear();
        return *read_model_bundle(target);
    }
    return bundle;
}
} // namespace receiver
