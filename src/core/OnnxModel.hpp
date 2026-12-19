// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace utau::core {

/// An ONNX model run through an ONNX Runtime library loaded at run time (dlopen), so the base
/// program neither links nor ships it: features that need it download the library.
class OnnxModel {
public:
    struct Input {
        std::string name;
        std::vector<std::int64_t> shape;
        std::vector<float> floats;        ///< Used when `ints` is empty
        std::vector<std::int64_t> ints;
    };

    /// `runtimeLib` is the path of libonnxruntime.so.<version>.
    static std::unique_ptr<OnnxModel> load(const std::string& runtimeLib, const std::string& modelPath,
                                           std::string& error);
    ~OnnxModel();
    OnnxModel(const OnnxModel&) = delete;
    OnnxModel& operator=(const OnnxModel&) = delete;

    const std::vector<std::string>& inputNames() const { return m_inputs; }
    const std::vector<std::string>& outputNames() const { return m_outputs; }
    bool hasInput(const std::string& name) const;

    /// Runs the model and returns the float tensor `output` flattened.
    bool run(const std::vector<Input>& inputs, const std::string& output, std::vector<float>& values,
             std::string& error);

private:
    OnnxModel() = default;
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::vector<std::string> m_inputs;
    std::vector<std::string> m_outputs;
};

} // namespace utau::core
