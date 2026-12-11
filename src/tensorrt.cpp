#include "receiver/backend.hpp"
#include "receiver/model.hpp"
#include "receiver/engine.hpp"
#include <NvInfer.h>
#include <NvOnnxParser.h>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#endif
#include <cuda_runtime.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#if NV_TENSORRT_MAJOR != 10
#error This backend targets TensorRT 10.x. Use the documented SDK; TensorRT 11 requires a separate strongly typed model conversion.
#endif
namespace receiver {
void launch_preprocess(const uint8_t*, void*, bool, int, int, int, int, int, int, int, int, cudaStream_t);
void launch_half_to_float(const void*, float*, size_t, cudaStream_t);
static void checked(cudaError_t e) {
    if (e != cudaSuccess)
        throw std::runtime_error(std::string("CUDA: ") + cudaGetErrorString(e));
}
static bool float_tensor(const nvinfer1::ITensor* tensor) {
    return tensor && (tensor->getType() == nvinfer1::DataType::kFLOAT ||
                      tensor->getType() == nvinfer1::DataType::kHALF);
}
static void require_fp16(nvinfer1::INetworkDefinition& network, nvinfer1::IBuilderConfig& config) {
    using namespace nvinfer1;
    config.clearFlag(BuilderFlag::kTF32);
    config.setFlag(BuilderFlag::kOBEY_PRECISION_CONSTRAINTS);
    network.getInput(0)->setType(DataType::kHALF);
    network.getOutput(0)->setType(DataType::kHALF);
    for (int i = 0; i < network.getNbLayers(); ++i) {
        auto* layer = network.getLayer(i);
        const auto type = layer->getType();
        if (type == LayerType::kCAST || type == LayerType::kCONSTANT || type == LayerType::kSHAPE)
            continue;
        bool floating = false;
        for (int j = 0; j < layer->getNbInputs(); ++j)
            if (auto* input = layer->getInput(j); float_tensor(input) && !input->isShapeTensor())
                floating = true;
        for (int j = 0; j < layer->getNbOutputs(); ++j)
            if (auto* output = layer->getOutput(j); float_tensor(output) && !output->isShapeTensor()) {
                floating = true;
                layer->setOutputType(j, DataType::kHALF);
            }
        if (floating)
            layer->setPrecision(DataType::kHALF);
    }
}
class Log final : public nvinfer1::ILogger {
    std::mutex mutex_;
    std::string error_;

  public:
    std::string message() {
        std::lock_guard lock(mutex_);
        return error_;
    }
    void log(Severity s, const char* message) noexcept override {
        if (s <= Severity::kERROR)
            try {
                std::lock_guard lock(mutex_);
                error_ = message;
            } catch (...) {
            }
    }
};
std::string sha256(std::span<const uint8_t> data) {
    std::array<uint8_t, 32> digest{};
#ifdef _WIN32
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD object_size = 0, returned = 0;
    auto check = [](NTSTATUS s) {
        if (s < 0)
            throw std::runtime_error("SHA-256 failed");
    };
    check(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0));
    try {
        check(BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_size),
                                sizeof(object_size), &returned, 0));
        std::vector<uint8_t> object(object_size);
        check(BCryptCreateHash(alg, &hash, object.data(), object_size, nullptr, 0, 0));
        for (size_t offset = 0; offset < data.size();) {
            auto n = ULONG(std::min<size_t>(data.size() - offset, 1 << 20));
            check(BCryptHashData(hash, const_cast<PUCHAR>(data.data() + offset), n, 0));
            offset += n;
        }
        check(BCryptFinishHash(hash, digest.data(), ULONG(digest.size()), 0));
        BCryptDestroyHash(hash);
        hash = nullptr;
    } catch (...) {
        if (hash)
            BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(alg, 0);
        throw;
    }
    BCryptCloseAlgorithmProvider(alg, 0);
#else
    auto* raw = EVP_MD_CTX_new();
    if (!raw)
        throw std::runtime_error("SHA-256 context creation failed");
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(raw, &EVP_MD_CTX_free);
    unsigned int length = 0;
    if (EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr) != 1 ||
        EVP_DigestUpdate(context.get(), data.data(), data.size()) != 1 ||
        EVP_DigestFinal_ex(context.get(), digest.data(), &length) != 1 ||
        length != static_cast<unsigned int>(digest.size()))
        throw std::runtime_error("SHA-256 failed");
#endif
    std::ostringstream out;
    for (auto v : digest)
        out << std::hex << std::setw(2) << std::setfill('0') << int(v);
    return out.str();
}
static std::vector<uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
        throw std::runtime_error("Cannot open " + path.string());
    auto n = f.tellg();
    if (n <= 0 || n > std::streamoff(1024ull * 1024 * 1024))
        throw std::runtime_error("Invalid/oversized model or engine");
    std::vector<uint8_t> b(static_cast<size_t>(n));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(b.data()), n);
    if (!f)
        throw std::runtime_error("Incomplete model read");
    return b;
}
class CudaPinnedFrameMemory final : public FrameMemoryResource {
    uint8_t* try_allocate(size_t bytes) override {
        void* data = nullptr;
        if (cudaHostAlloc(&data, bytes, cudaHostAllocPortable) == cudaSuccess)
            return static_cast<uint8_t*>(data);
        (void)cudaGetLastError();
        return nullptr;
    }
    void deallocate(uint8_t* data, size_t) noexcept override {
        (void)cudaFreeHost(data);
    }
    bool cuda_pinned() const noexcept override { return true; }
};

class TrtBackend final : public Backend, private InferencePipeline {
    Log log_;
    std::unique_ptr<nvinfer1::IRuntime> runtime_;
    std::unique_ptr<nvinfer1::ICudaEngine> engine_;
    std::unique_ptr<nvinfer1::IExecutionContext> context_;
    cudaStream_t stream_ = nullptr;
    cudaGraphExec_t inference_graph_ = nullptr;
    struct Slot {
        cudaEvent_t begin = nullptr, uploaded = nullptr, preprocess = nullptr;
        cudaEvent_t prepared = nullptr, inferred = nullptr, done = nullptr;
        uint8_t* pinned = nullptr;
        uint8_t* raw = nullptr;
        float* host_output = nullptr;
        double host_copy_ms = 0;
        std::shared_ptr<const Frame> frame;
    };
    std::array<Slot, 2> slots_;
    cudaStream_t upload_stream_ = nullptr, notification_stream_ = nullptr;
    std::function<void()> wake_;
    size_t head_ = 0, in_flight_ = 0;
    void* input_ = nullptr;
    float* output_ = nullptr;
    bool half_input_ = false;
    void* half_output_ = nullptr;
    int size_ = 0, classes_ = 0, count_ = 0;
    size_t output_count_ = 0;
    std::string input_name_, output_name_, description_;
    std::vector<std::string> names_;
    void cleanup() {
        if (upload_stream_)
            (void)cudaStreamSynchronize(upload_stream_);
        if (stream_)
            (void)cudaStreamSynchronize(stream_);
        if (notification_stream_)
            (void)cudaStreamSynchronize(notification_stream_);
        if (inference_graph_)
            cudaGraphExecDestroy(inference_graph_);
        for (auto& slot : slots_) {
            if (slot.raw)
                cudaFree(slot.raw);
            if (slot.pinned)
                cudaFreeHost(slot.pinned);
            if (slot.host_output)
                cudaFreeHost(slot.host_output);
            for (auto event :
                 {slot.begin, slot.uploaded, slot.preprocess, slot.prepared, slot.inferred, slot.done})
                if (event)
                    cudaEventDestroy(event);
        }
        if (upload_stream_)
            cudaStreamDestroy(upload_stream_);
        if (notification_stream_)
            cudaStreamDestroy(notification_stream_);
        if (input_)
            cudaFree(input_);
        if (output_)
            cudaFree(output_);
        if (half_output_)
            cudaFree(half_output_);
        if (stream_)
            cudaStreamDestroy(stream_);
    }

    void prepare_inference_graph() {
        // The context, its device buffers and its batch-one input shape stay
        // fixed for this backend's lifetime. Capture only the inference so
        // incoming frame sizes and pixel formats can still vary.
        if (cudaStreamBeginCapture(stream_, cudaStreamCaptureModeThreadLocal) == cudaSuccess) {
            const bool enqueued = context_->enqueueV3(stream_);
            cudaGraph_t graph = nullptr;
            const auto captured = cudaStreamEndCapture(stream_, &graph);
            cudaGraphExec_t executable = nullptr;
            if (enqueued && captured == cudaSuccess && graph &&
                cudaGraphInstantiateWithFlags(&executable, graph, 0) == cudaSuccess &&
                cudaGraphLaunch(executable, stream_) == cudaSuccess)
                inference_graph_ = executable;
            else if (executable)
                cudaGraphExecDestroy(executable);
            if (graph)
                cudaGraphDestroy(graph);
        }
        if (!inference_graph_) {
            // Some layers need CPU interaction during enqueue. Verify that
            // eager inference still works after a rejected capture.
            (void)cudaGetLastError();
            if (!context_->enqueueV3(stream_))
                throw std::runtime_error("TensorRT warmup failed after graph capture: " + log_.message());
        }
        checked(cudaStreamSynchronize(stream_));
    }

  public:
    explicit TrtBackend(const Settings& s, const BackendProgress& progress,
                        const std::filesystem::path& export_engine = {}) {
        try {
            initialize(s, progress, export_engine);
        } catch (...) {
            cleanup();
            throw;
        }
    }
    ~TrtBackend() override {
        cleanup();
    }
    std::string description() const override {
        return description_;
    }
    std::vector<std::string> class_names() const override {
        return names_;
    }
    std::shared_ptr<FrameMemoryResource>
    frame_memory_resource(const std::shared_ptr<FrameMemoryResource>& previous) const override {
        if (std::dynamic_pointer_cast<CudaPinnedFrameMemory>(previous))
            return previous;
        return std::make_shared<CudaPinnedFrameMemory>();
    }
    int input_size() const override {
        return size_;
    }
    std::vector<int> supported_sizes() const override {
        const auto shape = engine_->getTensorShape(input_name_.c_str());
        if (shape.nbDims == 4 && shape.d[2] > 0 && shape.d[3] > 0)
            return {size_};
        const auto lo = engine_->getProfileShape(input_name_.c_str(), 0, nvinfer1::OptProfileSelector::kMIN);
        const auto hi = engine_->getProfileShape(input_name_.c_str(), 0, nvinfer1::OptProfileSelector::kMAX);
        std::vector<int> sizes;
        if (lo.nbDims == 4 && hi.nbDims == 4) {
            for (int size : {160, 256, 320, 416, 512, 640, size_})
                if (size >= lo.d[2] && size >= lo.d[3] && size <= hi.d[2] && size <= hi.d[3])
                    sizes.push_back(size);
        }
        std::sort(sizes.begin(), sizes.end());
        sizes.erase(std::unique(sizes.begin(), sizes.end()), sizes.end());
        return sizes;
    }
    std::pair<size_t, size_t> device_memory() const override {
        size_t free = 0, total = 0;
        checked(cudaMemGetInfo(&free, &total));
        return {free, total};
    }
    void initialize(const Settings& s, const BackendProgress& progress,
                    const std::filesystem::path& export_engine) {
        auto report = [&](const std::string& message) {
            if (progress)
                progress(message);
        };
        report("TensorRT: inspecting CUDA device");
        size_ = s.input_size;
        checked(cudaSetDevice(0));
        cudaDeviceProp props{};
        checked(cudaGetDeviceProperties(&props, 0));
        if (props.major < 7)
            throw std::runtime_error("TensorRT FP16 deployment requires a supported NVIDIA GPU");
        report("TensorRT: reading and verifying model");
        auto model = read_file(s.model);
        auto hash = sha256(model);
        auto extension = std::filesystem::path(s.model).extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });
        const bool direct_engine = extension == ".engine";
        if (!export_engine.empty() && extension != ".onnx")
            throw std::runtime_error("Building an engine requires an ONNX model");
        const auto metadata = s.metadata.empty() ? s.model + ".json" : s.metadata;
        std::ifstream mf(metadata);
        if (!mf && !s.metadata.empty())
            throw std::runtime_error(direct_engine
                                         ? "Cannot open selected engine metadata file: " + metadata
                                         : "Missing model manifest. Export with tools/export_model.py");
        nlohmann::json meta;
        runtime_.reset(nvinfer1::createInferRuntime(log_));
        if (!runtime_)
            throw std::runtime_error("TensorRT runtime creation failed: " + log_.message());
        if (direct_engine) {
            auto payload = inspect_engine_payload(model);
            meta = payload.metadata;
            if (mf)
                mf >> meta;
            names_ = engine_class_names(meta, hash);
            classes_ = int(names_.size());
            for (int c : s.classes)
                if (c >= classes_)
                    throw std::runtime_error("Selected class is absent from engine");
            report("TensorRT: loading selected engine");
            engine_.reset(runtime_->deserializeCudaEngine(model.data() + payload.offset,
                                                          model.size() - payload.offset));
            if (!engine_)
                throw std::runtime_error(
                    "Cannot load TensorRT engine; check GPU, TensorRT version and required plugins: " +
                    log_.message());
        } else {
            if (mf)
                mf >> meta;
            else {
                auto embedded = inspect_onnx(model);
                meta = embedded.metadata;
                if (meta.value("task", "") != "detect" || embedded.names.empty())
                    throw std::runtime_error(
                        "ONNX needs embedded detection class metadata or a verified manifest");
                meta["names"] = embedded.names;
                meta["version"] = 1;
                meta["layout"] = "NCHW";
                meta["output"] = "raw_yolo11";
                meta["sha256"] = hash;
            }
            if (meta.at("version") != 1 || meta.at("task") != "detect" || meta.at("layout") != "NCHW" ||
                (meta.at("output") != "raw_yolo11" && meta.at("output") != "raw_yolo_omni") ||
                meta.at("sha256") != hash)
                throw std::runtime_error(
                    "Model manifest mismatch; export a verified raw YOLO11 or YOLO-Omni detection model");
            names_ = engine_class_names(meta, hash);
            classes_ = int(names_.size());
            for (int c : s.classes)
                if (c >= classes_)
                    throw std::runtime_error("Selected class is absent from model");
            int driver = 0, runtime_version = 0;
            checked(cudaDriverGetVersion(&driver));
            checked(cudaRuntimeGetVersion(&runtime_version));
            std::string key = hash + ":" + std::to_string(size_) + ":" + props.name + ":" +
                              std::to_string(NV_TENSORRT_VERSION) + ":" + std::to_string(driver) + ":" +
                              std::to_string(runtime_version) + ":fp16-v1:" + std::to_string(classes_);
            auto cache_key = sha256(Bytes(reinterpret_cast<const uint8_t*>(key.data()), key.size()));
            const auto cache = export_engine.empty() ? std::filesystem::path("cache") / (cache_key + ".engine")
                                                     : export_engine;
            if (export_engine.empty())
                std::filesystem::create_directories(cache.parent_path());
            if (export_engine.empty() && std::filesystem::exists(cache)) {
                report("TensorRT: loading cached engine");
                auto data = read_file(cache);
                engine_.reset(runtime_->deserializeCudaEngine(data.data(), data.size()));
            }
            if (!engine_) {
                report("TensorRT: parsing ONNX model");
                std::unique_ptr<nvinfer1::IBuilder> builder(nvinfer1::createInferBuilder(log_));
                if (!builder)
                    throw std::runtime_error("TensorRT builder failed");
                std::unique_ptr<nvinfer1::INetworkDefinition> network(builder->createNetworkV2(0));
                if (!network)
                    throw std::runtime_error("TensorRT network creation failed");
                std::unique_ptr<nvonnxparser::IParser> parser(nvonnxparser::createParser(*network, log_));
                if (!parser)
                    throw std::runtime_error("ONNX parser creation failed");
                if (!parser->parse(model.data(), model.size()))
                    throw std::runtime_error("ONNX parsing failed: " + log_.message());
                if (network->getNbInputs() != 1 || network->getNbOutputs() != 1)
                    throw std::runtime_error(
                        "Expected one detection input/output; pose/segmentation/NMS exports are unsupported");
                auto* input = network->getInput(0);
                auto dims = input->getDimensions();
                auto out = network->getOutput(0)->getDimensions();
                if (dims.nbDims != 4 || (dims.d[0] != 1 && dims.d[0] != -1) || dims.d[1] != 3 ||
                    (dims.d[2] != -1 && dims.d[2] != size_) || (dims.d[3] != -1 && dims.d[3] != size_) ||
                    out.nbDims != 3 || (out.d[1] != 4 + classes_ && out.d[1] != -1) ||
                    !float_tensor(input) || !float_tensor(network->getOutput(0)))
                    throw std::runtime_error(
                        "Expected FP16 or FP32 [1,3,H,W] and [1,4+classes,N]; fixed model size "
                        "must match selected input");
                std::unique_ptr<nvinfer1::IBuilderConfig> config(builder->createBuilderConfig());
                if (!config)
                    throw std::runtime_error("Cannot create TensorRT build configuration");
                config->setMemoryPoolLimit(nvinfer1::MemoryPoolType::kWORKSPACE, 1024ull * 1024 * 1024);
                config->setFlag(nvinfer1::BuilderFlag::kFP16);
                if (!export_engine.empty())
                    require_fp16(*network, *config);
                // Profiles are owned by IBuilder; their destructor is protected.
                auto* profile = builder->createOptimizationProfile();
                if (!profile)
                    throw std::runtime_error("Cannot create optimization profile");
                if (dims.d[0] == -1 || dims.d[2] == -1 || dims.d[3] == -1) {
                    for (auto selector :
                         {nvinfer1::OptProfileSelector::kMIN, nvinfer1::OptProfileSelector::kOPT,
                          nvinfer1::OptProfileSelector::kMAX})
                        if (!profile->setDimensions(input->getName(), selector,
                                                    nvinfer1::Dims4{1, 3, size_, size_}))
                            throw std::runtime_error("Invalid optimization dimensions");
                    if (config->addOptimizationProfile(profile) < 0)
                        throw std::runtime_error("Invalid TensorRT profile");
                }
                report("TensorRT: building FP16 engine");
                std::unique_ptr<nvinfer1::IHostMemory> serialized(
                    builder->buildSerializedNetwork(*network, *config));
                if (!serialized)
                    throw std::runtime_error("TensorRT engine build failed: " + log_.message());
                engine_.reset(runtime_->deserializeCudaEngine(serialized->data(), serialized->size()));
                if (!engine_)
                    throw std::runtime_error("Engine deserialization failed");
                auto tmp = cache;
                tmp += ".tmp";
                report(export_engine.empty() ? "TensorRT: caching engine" : "TensorRT: saving FP16 engine");
                {
                    std::ofstream f(tmp, std::ios::binary);
                    f.write(static_cast<const char*>(serialized->data()),
                            std::streamsize(serialized->size()));
                    if (!f)
                        throw std::runtime_error("Engine write failed");
                }
                std::error_code error;
                if (export_engine.empty())
                    std::filesystem::remove(cache, error);
                std::filesystem::rename(tmp, cache);
                auto engine_meta = meta;
                engine_meta["sha256"] =
                    sha256(Bytes(static_cast<const uint8_t*>(serialized->data()), serialized->size()));
                engine_meta["format"] = "tensorrt_engine";
                engine_meta["input_size"] = size_;
                engine_meta["dynamic"] = false;
                if (!export_engine.empty())
                    engine_meta["precision"] = "fp16";
                std::ofstream sidecar(cache.string() + ".json");
                sidecar << engine_meta.dump(2) << '\n';
                if (!sidecar)
                    throw std::runtime_error("Engine metadata write failed");
            }
        } // ONNX builds/cache; selected .engine files never enter the builder.
        if (engine_->getNbIOTensors() != 2)
            throw std::runtime_error("Engine must have one image input and one raw detection output");
        for (int i = 0; i < 2; ++i) {
            const char* name = engine_->getIOTensorName(i);
            auto type = engine_->getTensorDataType(name);
            if (!export_engine.empty() && type != nvinfer1::DataType::kHALF)
                throw std::runtime_error("TensorRT engine did not retain FP16 input and output");
            if (type != nvinfer1::DataType::kFLOAT && type != nvinfer1::DataType::kHALF)
                throw std::runtime_error("Engine I/O must be float32 or float16");
            if (engine_->getTensorLocation(name) != nvinfer1::TensorLocation::kDEVICE ||
                engine_->getTensorFormat(name) != nvinfer1::TensorFormat::kLINEAR ||
                engine_->getTensorVectorizedDim(name) != -1 || engine_->isShapeInferenceIO(name))
                throw std::runtime_error("Engine I/O must use unvectorized linear device tensors");
            if (engine_->getTensorIOMode(name) == nvinfer1::TensorIOMode::kINPUT)
                input_name_ = name;
            else
                output_name_ = name;
        }
        if (input_name_.empty() || output_name_.empty())
            throw std::runtime_error("Missing engine input/output");
        auto required = engine_->getTensorShape(input_name_.c_str());
        if (required.nbDims == 4 && required.d[2] > 0 && required.d[3] == required.d[2])
            size_ = required.d[2];
        else if (direct_engine && s.auto_size) {
            auto preferred =
                engine_->getProfileShape(input_name_.c_str(), 0, nvinfer1::OptProfileSelector::kOPT);
            if (preferred.nbDims == 4 && preferred.d[0] == 1 && preferred.d[1] == 3 &&
                preferred.d[2] == preferred.d[3])
                size_ = preferred.d[2];
        }
        if (size_ < 32 || size_ > 1024 || size_ % 32)
            throw std::runtime_error("Engine input size must be 32..1024 in multiples of 32");
        context_.reset(engine_->createExecutionContext());
        if (!context_ || !context_->setInputShape(input_name_.c_str(), nvinfer1::Dims4{1, 3, size_, size_}))
            throw std::runtime_error("Cannot select model input size");
        auto out = context_->getTensorShape(output_name_.c_str());
        auto in = context_->getTensorShape(input_name_.c_str());
        if (in.nbDims < 0 || out.nbDims < 0)
            throw std::runtime_error(
                "Engine input/output shapes remain unresolved for the selected processing size");
        count_ =
            validate_engine_shape({in.d, size_t(in.nbDims)}, {out.d, size_t(out.nbDims)}, size_, classes_);
        output_count_ = size_t(classes_ + 4) * count_;
        report("TensorRT: allocating CUDA buffers");
        checked(cudaStreamCreateWithFlags(&stream_, cudaStreamNonBlocking));
        const bool pipelined = s.tensorrt_pipeline && s.frame_source == "udp";
        if (pipelined) {
            checked(cudaStreamCreateWithFlags(&upload_stream_, cudaStreamNonBlocking));
            checked(cudaStreamCreateWithFlags(&notification_stream_, cudaStreamNonBlocking));
        }
        for (size_t i = 0; i < (pipelined ? slots_.size() : 1); ++i) {
            auto& slot = slots_[i];
            for (auto* event : {&slot.begin, &slot.prepared, &slot.inferred, &slot.done})
                checked(cudaEventCreate(event));
            if (pipelined) {
                checked(cudaEventCreate(&slot.uploaded));
                checked(cudaEventCreate(&slot.preprocess));
            }
            checked(cudaMallocHost(reinterpret_cast<void**>(&slot.pinned), max_frame_bytes));
            checked(cudaMalloc(reinterpret_cast<void**>(&slot.raw), max_frame_bytes));
            checked(
                cudaMallocHost(reinterpret_cast<void**>(&slot.host_output), output_count_ * sizeof(float)));
        }
        half_input_ = engine_->getTensorDataType(input_name_.c_str()) == nvinfer1::DataType::kHALF;
        const size_t input_bytes = size_t(3) * size_ * size_ * (half_input_ ? sizeof(uint16_t) : sizeof(float));
        checked(cudaMalloc(&input_, input_bytes));
        checked(cudaMalloc(reinterpret_cast<void**>(&output_), output_count_ * sizeof(float)));
        if (engine_->getTensorDataType(output_name_.c_str()) == nvinfer1::DataType::kHALF)
            checked(cudaMalloc(&half_output_, output_count_ * 2));
        if (!context_->setTensorAddress(input_name_.c_str(), input_) ||
            !context_->setTensorAddress(output_name_.c_str(), half_output_ ? half_output_ : output_))
            throw std::runtime_error("Cannot bind TensorRT tensors");
        description_ = std::string(direct_engine ? "TensorRT engine" : "TensorRT FP16") + " / " +
                       std::string(props.name) + " / " + std::to_string(size_) + "x" + std::to_string(size_);
        report("TensorRT: warming engine");
        checked(cudaMemsetAsync(input_, 0, input_bytes, stream_));
        for (int i = 0; i < 10; ++i)
            if (!context_->enqueueV3(stream_))
                throw std::runtime_error("TensorRT warmup failed");
        checked(cudaStreamSynchronize(stream_));
        prepare_inference_graph();
        if (inference_graph_)
            description_ += " / CUDA Graph";
        if (pipelined)
            description_ += " / overlap";
    }
    Inference run(const Frame& frame) override {
        if (in_flight_)
            throw std::logic_error("TensorRT pipeline must be empty before synchronous inference");
        // The synchronous caller owns the frame. Drain queued reads if a later CUDA call fails.
        try {
            enqueue(slots_[0], frame, false);
            return collect(slots_[0], false);
        } catch (...) {
            (void)cudaStreamSynchronize(stream_);
            throw;
        }
    }
    InferencePipeline* pipeline() override {
        return upload_stream_ ? this : nullptr;
    }

  private:
    void set_wake(std::function<void()> wake) override {
        if (notification_stream_)
            checked(cudaStreamSynchronize(notification_stream_));
        wake_ = std::move(wake);
    }
    static void CUDART_CB notify_completion(void* backend) noexcept {
        const auto& wake = static_cast<TrtBackend*>(backend)->wake_;
        if (wake)
            wake();
    }
    void submit(std::shared_ptr<const Frame> frame) override {
        if (in_flight_ == slots_.size())
            throw std::logic_error("TensorRT pipeline is full");
        auto& slot = slots_[(head_ + in_flight_) % slots_.size()];
        slot.frame = std::move(frame);
        enqueue(slot, *slot.frame, true);
        ++in_flight_;
        // Keep the CUDA callback off the inference stream so CPU scheduling
        // cannot hold up the next GPU job.
        if (wake_) {
            checked(cudaStreamWaitEvent(notification_stream_, slot.done, 0));
            checked(cudaLaunchHostFunc(notification_stream_, notify_completion, this));
        }
    }
    bool ready() const override {
        if (!in_flight_)
            return false;
        const auto status = cudaEventQuery(slots_[head_].done);
        if (status == cudaErrorNotReady)
            return false;
        checked(status);
        return true;
    }
    Inference take() override {
        if (!in_flight_)
            throw std::logic_error("TensorRT pipeline is empty");
        auto& slot = slots_[head_];
        auto result = collect(slot, true);
        slot.frame.reset();
        head_ = (head_ + 1) % slots_.size();
        --in_flight_;
        return result;
    }
    void discard() override {
        while (in_flight_)
            take();
    }

    void enqueue(Slot& slot, const Frame& frame, bool pipelined) {
        const auto& h = frame.header;
        auto b = letterbox(h.width, h.height, size_);
        const auto* source = frame.pixels.data();
        slot.host_copy_ms = 0;
        if (!frame.cuda_pinned()) {
            const auto copy_start = now_ns();
            std::memcpy(slot.pinned, source, h.bytes);
            slot.host_copy_ms = double(now_ns() - copy_start) / 1e6;
            source = slot.pinned;
        }
        const auto upload = pipelined ? upload_stream_ : stream_;
        checked(cudaEventRecord(slot.begin, upload));
        checked(cudaMemcpyAsync(slot.raw, source, h.bytes, cudaMemcpyHostToDevice, upload));
        if (pipelined) {
            checked(cudaEventRecord(slot.uploaded, upload));
            checked(cudaStreamWaitEvent(stream_, slot.uploaded, 0));
            checked(cudaEventRecord(slot.preprocess, stream_));
        }
        launch_preprocess(slot.raw, input_, half_input_, h.width, h.height, h.format == 1 ? 3 : 4, size_,
                          b.resized_w, b.resized_h, b.left, b.top, stream_);
        checked(cudaGetLastError());
        checked(cudaEventRecord(slot.prepared, stream_));
        if (inference_graph_)
            checked(cudaGraphLaunch(inference_graph_, stream_));
        else if (!context_->enqueueV3(stream_))
            throw std::runtime_error("TensorRT inference failed: " + log_.message());
        checked(cudaEventRecord(slot.inferred, stream_));
        if (half_output_) {
            launch_half_to_float(half_output_, output_, output_count_, stream_);
            checked(cudaGetLastError());
        }
        checked(cudaMemcpyAsync(slot.host_output, output_, output_count_ * sizeof(float),
                                cudaMemcpyDeviceToHost, stream_));
        checked(cudaEventRecord(slot.done, stream_));
    }
    Inference collect(Slot& slot, bool pipelined) {
        checked(cudaEventSynchronize(slot.done));
        float upload = 0, preprocess = 0, infer = 0, download = 0;
        if (pipelined) {
            checked(cudaEventElapsedTime(&upload, slot.begin, slot.uploaded));
            checked(cudaEventElapsedTime(&preprocess, slot.preprocess, slot.prepared));
        } else
            checked(cudaEventElapsedTime(&upload, slot.begin, slot.prepared));
        checked(cudaEventElapsedTime(&infer, slot.prepared, slot.inferred));
        checked(cudaEventElapsedTime(&download, slot.inferred, slot.done));
        return {{slot.host_output, output_count_},
                count_,
                classes_,
                slot.host_copy_ms + upload + preprocess + download,
                infer};
    }
};
std::unique_ptr<Backend> make_tensorrt_backend(const Settings& settings, const BackendProgress& progress) {
    return std::make_unique<TrtBackend>(settings, progress);
}
void build_fp16_engine(const Settings& settings, const std::filesystem::path& output, const BackendProgress& progress) {
    TrtBackend engine(prepare_model_settings(settings), progress, output);
}
} // namespace receiver
