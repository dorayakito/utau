// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/OnnxModel.hpp"

#include <onnxruntime_c_api.h>

#include <dlfcn.h>

#include <algorithm>
#include <thread>

namespace utau::core {

struct OnnxModel::Impl {
    void* lib = nullptr;
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    OrtSessionOptions* options = nullptr;
    OrtSession* session = nullptr;
    OrtMemoryInfo* memory = nullptr;

    ~Impl() {
        if (api) {
            if (memory) api->ReleaseMemoryInfo(memory);
            if (session) api->ReleaseSession(session);
            if (options) api->ReleaseSessionOptions(options);
            if (env) api->ReleaseEnv(env);
        }
        // The library stays loaded: unloading ONNX Runtime while its thread pools wind down
        // is not safe, and loading it again is cheap.
    }

    /// Consumes `status`; true when it was a success.
    bool ok(OrtStatus* status, std::string& error) const {
        if (!status) return true;
        error = api->GetErrorMessage(status);
        api->ReleaseStatus(status);
        return false;
    }
};

std::unique_ptr<OnnxModel> OnnxModel::load(const std::string& runtimeLib, const std::string& modelPath,
                                           std::string& error) {
    std::unique_ptr<OnnxModel> model(new OnnxModel());
    model->m_impl = std::make_unique<Impl>();
    Impl& m = *model->m_impl;

    m.lib = dlopen(runtimeLib.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!m.lib) {
        const char* why = dlerror();
        error = std::string("cannot load ONNX Runtime: ") + (why ? why : runtimeLib);
        return nullptr;
    }
    using GetApiBase = const OrtApiBase* (*)();
    auto getBase = reinterpret_cast<GetApiBase>(dlsym(m.lib, "OrtGetApiBase"));
    if (!getBase) {
        error = "not an ONNX Runtime library: " + runtimeLib;
        return nullptr;
    }
    m.api = getBase()->GetApi(ORT_API_VERSION);
    if (!m.api) {
        error = std::string("ONNX Runtime ") + getBase()->GetVersionString() + " is older than this program needs";
        return nullptr;
    }
    if (!m.ok(m.api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "utau-rt", &m.env), error)) return nullptr;
    if (!m.ok(m.api->CreateSessionOptions(&m.options), error)) return nullptr;
    const int threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency() / 2u, 1u, 8u));
    if (!m.ok(m.api->SetIntraOpNumThreads(m.options, threads), error)) return nullptr;
    if (!m.ok(m.api->CreateSession(m.env, modelPath.c_str(), m.options, &m.session), error)) return nullptr;
    if (!m.ok(m.api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &m.memory), error)) return nullptr;

    OrtAllocator* alloc = nullptr;
    if (!m.ok(m.api->GetAllocatorWithDefaultOptions(&alloc), error)) return nullptr;
    auto names = [&](bool inputs, std::vector<std::string>& out) {
        size_t count = 0;
        if (!m.ok(inputs ? m.api->SessionGetInputCount(m.session, &count)
                         : m.api->SessionGetOutputCount(m.session, &count), error)) return false;
        for (size_t i = 0; i < count; ++i) {
            char* name = nullptr;
            if (!m.ok(inputs ? m.api->SessionGetInputName(m.session, i, alloc, &name)
                             : m.api->SessionGetOutputName(m.session, i, alloc, &name), error)) return false;
            out.emplace_back(name);
            if (OrtStatus* st = m.api->AllocatorFree(alloc, name)) m.api->ReleaseStatus(st);
        }
        return true;
    };
    if (!names(true, model->m_inputs) || !names(false, model->m_outputs)) return nullptr;
    return model;
}

OnnxModel::~OnnxModel() = default;

bool OnnxModel::hasInput(const std::string& name) const {
    return std::find(m_inputs.begin(), m_inputs.end(), name) != m_inputs.end();
}

bool OnnxModel::run(const std::vector<Input>& inputs, const std::string& output, std::vector<float>& values,
                    std::string& error) {
    Impl& m = *m_impl;
    std::vector<OrtValue*> tensors;
    std::vector<const char*> inNames;
    struct Cleanup {
        const OrtApi* api;
        std::vector<OrtValue*>& v;
        ~Cleanup() { for (OrtValue* x : v) if (x) api->ReleaseValue(x); }
    } cleanup{m.api, tensors};

    for (const Input& in : inputs) {
        OrtValue* value = nullptr;
        const bool isInt = !in.ints.empty();
        void* data = isInt ? static_cast<void*>(const_cast<std::int64_t*>(in.ints.data()))
                           : static_cast<void*>(const_cast<float*>(in.floats.data()));
        const size_t bytes = isInt ? in.ints.size() * sizeof(std::int64_t) : in.floats.size() * sizeof(float);
        if (!m.ok(m.api->CreateTensorWithDataAsOrtValue(
                      m.memory, data, bytes, in.shape.data(), in.shape.size(),
                      isInt ? ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64 : ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &value),
                  error)) {
            return false;
        }
        tensors.push_back(value);
        inNames.push_back(in.name.c_str());
    }
    const char* outName = output.c_str();
    OrtValue* result = nullptr;
    if (!m.ok(m.api->Run(m.session, nullptr, inNames.data(), tensors.data(), tensors.size(), &outName, 1, &result),
              error)) {
        return false;
    }
    tensors.push_back(result); // released with the inputs
    OrtTensorTypeAndShapeInfo* info = nullptr;
    if (!m.ok(m.api->GetTensorTypeAndShape(result, &info), error)) return false;
    size_t count = 0;
    ONNXTensorElementDataType type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    const bool shapeOk = m.ok(m.api->GetTensorShapeElementCount(info, &count), error) &&
                         m.ok(m.api->GetTensorElementType(info, &type), error);
    m.api->ReleaseTensorTypeAndShapeInfo(info);
    if (!shapeOk) return false;
    if (type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
        error = "model output \"" + output + "\" is not float";
        return false;
    }
    float* data = nullptr;
    if (!m.ok(m.api->GetTensorMutableData(result, reinterpret_cast<void**>(&data)), error)) return false;
    values.assign(data, data + count);
    return true;
}

} // namespace utau::core
