#include "stem_separator.h"

#include <QCoreApplication>
#include <QFileInfo>

#include <algorithm>
#include <array>
#include <cmath>
#include <thread>

#ifdef JSSPACE_HAS_ORT
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#endif

#include <mutex>

#include "stem_dsp.h"

namespace stem {
namespace {

constexpr int kHop = 1024;
constexpr double kPi = 3.14159265358979323846;

struct Layout {
    int nfft = 6144;
    int bins = 3072;
    int chunkFrames = 8;
    // 模型 batch 维是动态的时，一次推理塞多个分块，减少往返、提高显卡占用。
    int batch = 1;
};

Layout layoutFromBins(int dimF)
{
    Layout layout;
    layout.bins = dimF > 0 ? dimF : 3072;
    layout.nfft = layout.bins * 2;
    return layout;
}

std::vector<float> hannWindow(int nfft)
{
    std::vector<float> window(static_cast<size_t>(nfft));
    for (int i = 0; i < nfft; ++i) {
        window[static_cast<size_t>(i)] =
            static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * i / nfft));
    }
    return window;
}

inline long long reflectIndex(long long index, long long length)
{
    if (length <= 1) {
        return 0;
    }
    while (index < 0 || index >= length) {
        if (index < 0) {
            index = -index;
        }
        if (index >= length) {
            index = 2 * length - 2 - index;
        }
    }
    return index;
}

}

struct MdxSeparator::Impl
{
#ifdef JSSPACE_HAS_ORT
    std::unique_ptr<Ort::Env> env;
    std::unique_ptr<Ort::Session> session;
    std::string inputName;
    std::string outputName;
#endif
    Layout layout;
    bool loaded = false;
    bool gpuActive = false;
    QString provider = QStringLiteral("CPU");
    QString gpuError;
    QString modelPath;
};

MdxSeparator::MdxSeparator()
    : m_impl(std::make_unique<Impl>())
{
}

MdxSeparator::~MdxSeparator() = default;

namespace {

#ifdef JSSPACE_HAS_ORT
#ifdef Q_OS_WIN
/// 已加载的 onnxruntime.dll，用于取 DirectML 执行器的导出函数。
HMODULE g_ortModule = nullptr;
#endif
#endif

bool ensureEngine()
{
#ifdef JSSPACE_HAS_ORT
#ifdef Q_OS_WIN
    static std::once_flag once;
    static bool ready = false;
    std::call_once(once, []() {
        HMODULE module = LoadLibraryW(L"onnxruntime.dll");
        if (!module) {
            return;
        }
        using GetApiBaseFn = const OrtApiBase *(ORT_API_CALL *)();
        auto getApiBase = reinterpret_cast<GetApiBaseFn>(
            reinterpret_cast<void *>(GetProcAddress(module, "OrtGetApiBase")));
        if (!getApiBase) {
            return;
        }
        const OrtApiBase *base = getApiBase();
        if (!base) {
            return;
        }
        const OrtApi *api = base->GetApi(ORT_API_VERSION);
        if (!api) {
            return;
        }
        Ort::InitApi(api);
        g_ortModule = module;
        ready = true;
    });
    return ready;
#else
    return false;
#endif
#else
    return false;
#endif
}

/// DirectML 执行器是否包含在当前 onnxruntime.dll 中。
bool dmlExported()
{
#ifdef JSSPACE_HAS_ORT
#ifdef Q_OS_WIN
    if (!ensureEngine() || g_ortModule == nullptr) {
        return false;
    }
    return GetProcAddress(g_ortModule, "OrtSessionOptionsAppendExecutionProvider_DML")
           != nullptr;
#else
    return false;
#endif
#else
    return false;
#endif
}

/// 追加 DirectML 执行器。
/// 注意：内置的 DML 执行器不认 SessionOptionsAppendExecutionProvider 的按名字接口，
/// 必须调用 onnxruntime.dll 导出的 OrtSessionOptionsAppendExecutionProvider_DML，
/// 否则会静默退回 CPU（这就是之前“显卡没有真正被调用”的原因）。
bool appendDirectMl(Ort::SessionOptions &options, QString *error)
{
#ifdef JSSPACE_HAS_ORT
#ifdef Q_OS_WIN
    if (!ensureEngine() || g_ortModule == nullptr) {
        if (error) {
            *error = QStringLiteral("onnxruntime.dll 未加载");
        }
        return false;
    }
    using AppendDmlFn = OrtStatus *(ORT_API_CALL *)(OrtSessionOptions *, int);
    auto append = reinterpret_cast<AppendDmlFn>(reinterpret_cast<void *>(
        GetProcAddress(g_ortModule, "OrtSessionOptionsAppendExecutionProvider_DML")));
    if (append == nullptr) {
        if (error) {
            *error = QStringLiteral("当前 onnxruntime.dll 不含 DirectML 执行器");
        }
        return false;
    }
    OrtStatus *status = append(options, 0);
    if (status == nullptr) {
        return true;
    }
    const OrtApi &api = Ort::GetApi();
    if (error) {
        *error = QString::fromLocal8Bit(api.GetErrorMessage(status));
    }
    api.ReleaseStatus(status);
    return false;
#else
    Q_UNUSED(options);
    if (error) {
        *error = QStringLiteral("当前平台不支持 DirectML");
    }
    return false;
#endif
#else
    Q_UNUSED(options);
    if (error) {
        *error = QStringLiteral("当前构建未内置分轨引擎");
    }
    return false;
#endif
}

}

bool MdxSeparator::engineAvailable()
{
    return ensureEngine();
}

bool MdxSeparator::gpuAvailable()
{
    static const bool available = dmlExported();
    return available;
}

QString MdxSeparator::defaultModelPath()
{
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        appDir + QStringLiteral("/models/Kim_Vocal_2.onnx"),
        appDir + QStringLiteral("/models/kim_vocal_2.onnx"),
        appDir + QStringLiteral("/models/mdx_vocal.onnx"),
    };
    for (const QString &path : candidates) {
        if (QFileInfo::exists(path)) {
            return path;
        }
    }
    return candidates.first();
}

bool MdxSeparator::load(const QString &modelPath, bool preferGpu, QString *error)
{
#ifdef JSSPACE_HAS_ORT
    m_impl->loaded = false;
    m_impl->session.reset();
    m_impl->gpuActive = false;
    m_impl->provider = QStringLiteral("CPU");
    m_impl->gpuError.clear();
    m_impl->modelPath = modelPath;
    if (!QFileInfo::exists(modelPath)) {
        if (error) {
            *error = QStringLiteral("未找到分轨模型：%1").arg(modelPath);
        }
        return false;
    }

    const unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    if (!ensureEngine()) {
        if (error) {
            *error = QStringLiteral("分轨引擎加载失败，缺少 onnxruntime.dll");
        }
        return false;
    }
    if (!m_impl->env) {
        m_impl->env =
            std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_WARNING, "jsspace-stem");
    }
    auto buildOptions = [threads](bool gpu) {
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(static_cast<int>(threads));
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        if (gpu) {
            // DirectML 需要关闭内存复用，并使用顺序执行。
            options.DisableMemPattern();
            options.SetExecutionMode(ORT_SEQUENTIAL);
        }
        return options;
    };

    const std::wstring path = modelPath.toStdWString();
    if (preferGpu) {
        QString appendError;
        Ort::SessionOptions gpuOptions = buildOptions(true);
        if (!appendDirectMl(gpuOptions, &appendError)) {
            m_impl->gpuError =
                QStringLiteral("DirectML 不可用：%1").arg(appendError);
        } else {
            try {
                m_impl->session = std::make_unique<Ort::Session>(*m_impl->env, path.c_str(),
                                                                 gpuOptions);
                m_impl->gpuActive = true;
                m_impl->provider = QStringLiteral("DirectML");
            } catch (const std::exception &ex) {
                m_impl->session.reset();
                m_impl->gpuError = QStringLiteral("DirectML 初始化失败：%1")
                                       .arg(QString::fromLocal8Bit(ex.what()));
            } catch (...) {
                m_impl->session.reset();
                m_impl->gpuError = QStringLiteral("DirectML 初始化失败：未知错误");
            }
        }
    }
    if (!m_impl->session) {
        try {
            m_impl->session =
                std::make_unique<Ort::Session>(*m_impl->env, path.c_str(), buildOptions(false));
        } catch (const std::exception &ex) {
            if (error) {
                *error =
                    QStringLiteral("加载分轨模型失败：%1").arg(QString::fromLocal8Bit(ex.what()));
            }
            return false;
        }
    }

    try {
        Ort::AllocatorWithDefaultOptions allocator;
        const auto inputNamePtr = m_impl->session->GetInputNameAllocated(0, allocator);
        const auto outputNamePtr = m_impl->session->GetOutputNameAllocated(0, allocator);
        m_impl->inputName = inputNamePtr.get();
        m_impl->outputName = outputNamePtr.get();

        const std::vector<int64_t> shape =
            m_impl->session->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
        int dimF = 3072;
        int dimT = 8;
        if (shape.size() == 4) {
            if (shape[2] > 0) {
                dimF = static_cast<int>(shape[2]);
            }
            if (shape[3] > 0) {
                dimT = static_cast<int>(shape[3]);
            }
        }
        m_impl->layout = layoutFromBins(dimF);
        m_impl->layout.chunkFrames = dimT > 0 ? dimT : 8;
        const bool dynamicBatch = shape.size() == 4 && shape[0] <= 0;
        m_impl->layout.batch = dynamicBatch ? 4 : 1;
    } catch (const std::exception &ex) {
        if (error) {
            *error = QStringLiteral("读取模型结构失败：%1").arg(QString::fromLocal8Bit(ex.what()));
        }
        m_impl->session.reset();
        return false;
    }

    m_impl->loaded = true;
    return true;
#else
    Q_UNUSED(modelPath);
    Q_UNUSED(preferGpu);
    if (error) {
        *error = QStringLiteral("当前构建未内置分轨引擎");
    }
    return false;
#endif
}

bool MdxSeparator::isLoaded() const
{
    return m_impl->loaded;
}

QString MdxSeparator::activeProvider() const
{
    return m_impl->provider;
}

QString MdxSeparator::gpuError() const
{
    return m_impl->gpuError;
}

bool MdxSeparator::reloadCpu(QString *error)
{
    const QString gpuFailure = m_impl->gpuError;
    const bool ok = load(m_impl->modelPath, false, error);
    // 保留回退原因，方便界面提示“显卡加速为何没生效”。
    m_impl->gpuError = gpuFailure;
    return ok;
}

bool MdxSeparator::separate(const std::vector<float> &stereo44k,
                            const std::function<void(int)> &progress,
                            const std::atomic_bool *cancel, std::vector<float> *vocals,
                            QString *error)
{
#ifdef JSSPACE_HAS_ORT
    if (!m_impl->loaded || !m_impl->session) {
        if (error) {
            *error = QStringLiteral("分轨模型未加载");
        }
        return false;
    }
    if (stereo44k.size() < 2048) {
        if (error) {
            *error = QStringLiteral("音频过短，无法分轨");
        }
        return false;
    }

    const long long length = static_cast<long long>(stereo44k.size() / 2);
    const Layout layout = m_impl->layout;
    const int nfft = layout.nfft;
    const int bins = layout.bins;
    const int chunkFrames = layout.chunkFrames;
    const int frames = static_cast<int>(length / kHop) + 1;
    const int chunks = (frames + chunkFrames - 1) / chunkFrames;

    const std::vector<float> window = hannWindow(nfft);
    Fft fft(nfft);
    if (!fft.valid()) {
        if (error) {
            *error = QStringLiteral("不支持的频谱长度：%1").arg(nfft);
        }
        return false;
    }

    std::vector<float> outL(static_cast<size_t>(length), 0.0f);
    std::vector<float> outR(static_cast<size_t>(length), 0.0f);
    std::vector<float> envelope(static_cast<size_t>(length), 0.0f);

    const size_t chunkStride = static_cast<size_t>(4) * bins * chunkFrames;
    int batchSize = layout.batch > 0 ? layout.batch : 1;
    std::vector<float> chunk(chunkStride * static_cast<size_t>(batchSize), 0.0f);
    std::vector<std::complex<float>> spectrum(bins);
    std::vector<std::complex<float>> frameSpectrum(nfft);
    std::vector<float> frameTime(nfft);

    const Ort::MemoryInfo memoryInfo =
        Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    std::array<int64_t, 4> inputShape{1, 4, bins, chunkFrames};
    // 名称保存为本地副本：显卡失败回退 CPU 时会重建 session，原指针可能失效。
    const std::string inputName = m_impl->inputName;
    const std::string outputName = m_impl->outputName;
    const char *inputNames[] = {inputName.c_str()};
    const char *outputNames[] = {outputName.c_str()};

    if (progress) {
        progress(0);
    }

    // 把一轨推理结果（一个分块的频谱）逆变换回时域并按窗叠加。
    auto writeChunk = [&](const float *result, int chunkIndex) {
        for (int f = 0; f < chunkFrames; ++f) {
            const int frameIndex = chunkIndex * chunkFrames + f;
            if (frameIndex >= frames) {
                break;
            }
            const long long start = static_cast<long long>(frameIndex) * kHop - nfft / 2;
            for (int channel = 0; channel < 2; ++channel) {
                const float *real =
                    result + static_cast<size_t>(bins) * chunkFrames * (channel * 2);
                const float *imag = real + static_cast<size_t>(bins) * chunkFrames;
                for (int b = 0; b < bins; ++b) {
                    frameSpectrum[static_cast<size_t>(b)] =
                        std::complex<float>(real[static_cast<size_t>(b) * chunkFrames + f],
                                            imag[static_cast<size_t>(b) * chunkFrames + f]);
                }
                // 实信号频谱共轭对称：补齐负频率，奈奎斯特置零，否则逆变换幅度减半。
                frameSpectrum[static_cast<size_t>(bins)] = std::complex<float>(0.0f, 0.0f);
                for (int b = 1; b < bins; ++b) {
                    frameSpectrum[static_cast<size_t>(nfft - b)] =
                        std::conj(frameSpectrum[static_cast<size_t>(b)]);
                }
                fft.inverse(frameSpectrum.data(), frameTime.data());
                float *dst = channel == 0 ? outL.data() : outR.data();
                for (int i = 0; i < nfft; ++i) {
                    const long long index = start + i;
                    if (index < 0 || index >= length) {
                        continue;
                    }
                    dst[static_cast<size_t>(index)] +=
                        frameTime[static_cast<size_t>(i)] * window[static_cast<size_t>(i)];
                }
            }
            for (int i = 0; i < nfft; ++i) {
                const long long index = start + i;
                if (index < 0 || index >= length) {
                    continue;
                }
                envelope[static_cast<size_t>(index)] +=
                    window[static_cast<size_t>(i)] * window[static_cast<size_t>(i)];
            }
        }
    };

    int chunkIndex = 0;
    while (chunkIndex < chunks) {
        if (cancel && cancel->load()) {
            if (error) {
                *error = QStringLiteral("已取消");
            }
            return false;
        }
        const int batchCount = std::min(batchSize, chunks - chunkIndex);
        std::fill(chunk.begin(), chunk.begin() + chunkStride * static_cast<size_t>(batchCount),
                  0.0f);

        for (int n = 0; n < batchCount; ++n) {
            float *slice = chunk.data() + chunkStride * static_cast<size_t>(n);
            for (int f = 0; f < chunkFrames; ++f) {
                const int frameIndex = (chunkIndex + n) * chunkFrames + f;
                if (frameIndex >= frames) {
                    break;
                }
                const long long start = static_cast<long long>(frameIndex) * kHop - nfft / 2;
                for (int channel = 0; channel < 2; ++channel) {
                    for (int i = 0; i < nfft; ++i) {
                        const long long index = reflectIndex(start + i, length);
                        frameTime[static_cast<size_t>(i)] =
                            stereo44k[static_cast<size_t>(2 * index + channel)]
                            * window[static_cast<size_t>(i)];
                    }
                    fft.forward(frameTime.data(), frameSpectrum.data());
                    float *base = slice + static_cast<size_t>(bins) * chunkFrames * (channel * 2);
                    for (int b = 0; b < bins; ++b) {
                        spectrum[static_cast<size_t>(b)] =
                            frameSpectrum[static_cast<size_t>(b)];
                        base[static_cast<size_t>(b) * chunkFrames + f] =
                            spectrum[static_cast<size_t>(b)].real();
                    }
                    base += static_cast<size_t>(bins) * chunkFrames;
                    for (int b = 0; b < bins; ++b) {
                        base[static_cast<size_t>(b) * chunkFrames + f] =
                            spectrum[static_cast<size_t>(b)].imag();
                    }
                }
            }
        }

        inputShape[0] = batchCount;
        Ort::Value input = Ort::Value::CreateTensor<float>(
            memoryInfo, chunk.data(), chunkStride * static_cast<size_t>(batchCount),
            inputShape.data(), inputShape.size());
        std::vector<Ort::Value> outputs;
        QString runError;
        auto runChunk = [&]() -> bool {
            try {
                outputs = m_impl->session->Run(Ort::RunOptions{nullptr}, inputNames, &input, 1,
                                               outputNames, 1);
                return true;
            } catch (const std::exception &ex) {
                runError = QString::fromLocal8Bit(ex.what());
                return false;
            } catch (...) {
                runError = QStringLiteral("未知错误");
                return false;
            }
        };
        bool ran = runChunk();
        if (!ran && m_impl->gpuActive) {
            // 显卡推理在运行期失败（驱动 / 显存问题），退回 CPU 重试，避免整首失败。
            const QString gpuFailure = runError;
            if (reloadCpu(nullptr)) {
                m_impl->gpuError =
                    QStringLiteral("DirectML 运行失败，已回退 CPU：%1").arg(gpuFailure);
                ran = runChunk();
            }
        }
        if (!ran) {
            if (batchCount > 1 && batchSize > 1) {
                // 模型 / 驱动不接受多分块批量，退回单块重跑本轮。
                batchSize = 1;
                chunk.assign(chunkStride, 0.0f);
                continue;
            }
            if (error) {
                *error = QStringLiteral("分轨推理失败：%1").arg(runError);
            }
            return false;
        }

        const float *result = outputs[0].GetTensorMutableData<float>();
        for (int n = 0; n < batchCount; ++n) {
            writeChunk(result + chunkStride * static_cast<size_t>(n), chunkIndex + n);
        }
        chunkIndex += batchCount;

        if (progress) {
            progress(static_cast<int>(100LL * chunkIndex / chunks));
        }
    }

    vocals->assign(static_cast<size_t>(length) * 2, 0.0f);
    for (long long i = 0; i < length; ++i) {
        const float norm = envelope[static_cast<size_t>(i)];
        const float scale = norm > 1e-6f ? 1.0f / norm : 0.0f;
        (*vocals)[static_cast<size_t>(2 * i)] = outL[static_cast<size_t>(i)] * scale;
        (*vocals)[static_cast<size_t>(2 * i) + 1] = outR[static_cast<size_t>(i)] * scale;
    }
    return true;
#else
    Q_UNUSED(stereo44k);
    Q_UNUSED(progress);
    Q_UNUSED(cancel);
    Q_UNUSED(vocals);
    if (error) {
        *error = QStringLiteral("当前构建未内置分轨引擎");
    }
    return false;
#endif
}

}
