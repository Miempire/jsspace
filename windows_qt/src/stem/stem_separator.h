#pragma once

#include <atomic>
#include <functional>
#include <memory>

#include <QString>

#include <vector>

namespace stem {

class MdxSeparator
{
public:
    MdxSeparator();
    ~MdxSeparator();

    static bool engineAvailable();
    static bool gpuAvailable();
    static QString defaultModelPath();

    bool load(const QString &modelPath, bool preferGpu, QString *error);
    bool isLoaded() const;

    bool separate(const std::vector<float> &stereo44k, const std::function<void(int)> &progress,
                  const std::atomic_bool *cancel, std::vector<float> *vocals, QString *error);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}
