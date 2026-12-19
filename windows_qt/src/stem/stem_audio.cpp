#include "stem_audio.h"

#include <QAudioBuffer>
#include <QAudioDecoder>
#include <QAudioFormat>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#endif

namespace stem {
namespace {

constexpr int kTargetRate = 44100;

float clampSample(float value)
{
    if (value > 1.0f) {
        return 1.0f;
    }
    if (value < -1.0f) {
        return -1.0f;
    }
    return value;
}

bool readWavFloat(const QString &path, AudioClip *clip, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("无法读取音频文件");
        }
        return false;
    }
    const QByteArray data = file.readAll();
    if (data.size() < 44 || !data.startsWith("RIFF") || data.mid(8, 4) != "WAVE") {
        if (error) {
            *error = QStringLiteral("不支持的音频格式");
        }
        return false;
    }
    int offset = 12;
    int formatTag = 0;
    int channels = 0;
    int sampleRate = 0;
    int bitsPerSample = 0;
    const char *pcm = nullptr;
    int pcmBytes = 0;
    while (offset + 8 <= data.size()) {
        const QByteArray id = data.mid(offset, 4);
        int size = 0;
        std::memcpy(&size, data.constData() + offset + 4, 4);
        const int body = offset + 8;
        if (size < 0 || body + size > data.size()) {
            break;
        }
        if (id == "fmt " && size >= 16) {
            std::memcpy(&formatTag, data.constData() + body, 2);
            std::memcpy(&channels, data.constData() + body + 2, 2);
            std::memcpy(&sampleRate, data.constData() + body + 4, 4);
            std::memcpy(&bitsPerSample, data.constData() + body + 14, 2);
        } else if (id == "data") {
            pcm = data.constData() + body;
            pcmBytes = size;
        }
        offset = body + size + (size & 1);
    }
    if (!pcm || channels <= 0 || sampleRate <= 0 || pcmBytes <= 0) {
        if (error) {
            *error = QStringLiteral("WAV 文件结构不完整");
        }
        return false;
    }
    if (channels > 2) {
        channels = 2;
    }
    const int bytesPerSample = bitsPerSample / 8;
    if (bytesPerSample <= 0 || (formatTag != 1 && formatTag != 3)) {
        if (error) {
            *error = QStringLiteral("WAV 编码不是 PCM，无法解码");
        }
        return false;
    }
    const int frameBytes = bytesPerSample * channels;
    const int totalFrames = pcmBytes / frameBytes;
    clip->sampleRate = sampleRate;
    clip->channels = channels;
    clip->samples.assign(static_cast<size_t>(totalFrames) * 2, 0.0f);
    for (int frame = 0; frame < totalFrames; ++frame) {
        for (int channel = 0; channel < 2; ++channel) {
            const int sourceChannel = channel < channels ? channel : 0;
            const char *ptr = pcm + frame * frameBytes + sourceChannel * bytesPerSample;
            float value = 0.0f;
            if (formatTag == 3 && bitsPerSample == 32) {
                std::memcpy(&value, ptr, 4);
            } else if (bitsPerSample == 16) {
                short raw = 0;
                std::memcpy(&raw, ptr, 2);
                value = static_cast<float>(raw) / 32768.0f;
            } else if (bitsPerSample == 24) {
                int raw = (static_cast<unsigned char>(ptr[2]) << 24)
                          | (static_cast<unsigned char>(ptr[1]) << 16)
                          | (static_cast<unsigned char>(ptr[0]) << 8);
                value = static_cast<float>(raw >> 8) / 2147483648.0f;
            } else if (bitsPerSample == 32) {
                int raw = 0;
                std::memcpy(&raw, ptr, 4);
                value = static_cast<float>(raw) / 2147483648.0f;
            } else if (bitsPerSample == 8) {
                value = (static_cast<unsigned char>(*ptr) - 128) / 128.0f;
            }
            clip->samples[static_cast<size_t>(frame) * 2 + channel] = value;
        }
    }
    return true;
}

void resampleLinear(AudioClip *clip, int targetRate)
{
    if (clip->sampleRate == targetRate || clip->sampleRate <= 0) {
        return;
    }
    const long long frames = static_cast<long long>(clip->samples.size() / 2);
    const long long outFrames =
        static_cast<long long>(frames * (static_cast<double>(targetRate) / clip->sampleRate));
    std::vector<float> out(static_cast<size_t>(outFrames) * 2, 0.0f);
    const double step = static_cast<double>(clip->sampleRate) / targetRate;
    for (long long i = 0; i < outFrames; ++i) {
        const double position = i * step;
        const long long index = static_cast<long long>(position);
        const double frac = position - index;
        const long long next = index + 1 < frames ? index + 1 : frames - 1;
        for (int channel = 0; channel < 2; ++channel) {
            const float a = clip->samples[static_cast<size_t>(index) * 2 + channel];
            const float b = clip->samples[static_cast<size_t>(next) * 2 + channel];
            out[static_cast<size_t>(i) * 2 + channel] =
                static_cast<float>(a + (b - a) * frac);
        }
    }
    clip->samples.swap(out);
    clip->sampleRate = targetRate;
}

}

bool decodeAudio(const QString &path, AudioClip *clip, QString *error)
{
    clip->samples.clear();
    if (!QFileInfo::exists(path)) {
        if (error) {
            *error = QStringLiteral("音频文件不存在");
        }
        return false;
    }

    QAudioFormat format;
    format.setSampleRate(kTargetRate);
    format.setChannelCount(2);
    format.setSampleFormat(QAudioFormat::Float);

    QAudioDecoder decoder;
    decoder.setSource(QUrl::fromLocalFile(path));
    decoder.setAudioFormat(format);

    QEventLoop loop;
    QByteArray pcm;
    QString failure;
    int sourceRate = kTargetRate;
    int sourceChannels = 2;
    QAudioFormat::SampleFormat sourceFormat = QAudioFormat::Float;

    QObject::connect(&decoder, &QAudioDecoder::bufferReady, &decoder,
                     [&decoder, &pcm, &sourceRate, &sourceChannels, &sourceFormat]() {
                         const QAudioBuffer buffer = decoder.read();
                         if (!buffer.isValid()) {
                             return;
                         }
                         const QAudioFormat actual = buffer.format();
                         sourceRate = actual.sampleRate();
                         sourceChannels = actual.channelCount();
                         sourceFormat = actual.sampleFormat();
                         pcm.append(buffer.constData<char>(), buffer.byteCount());
                     });
    QObject::connect(&decoder, &QAudioDecoder::finished, &loop, &QEventLoop::quit);
    QObject::connect(&decoder, qOverload<QAudioDecoder::Error>(&QAudioDecoder::error),
                     &decoder, [&decoder, &failure, &loop](QAudioDecoder::Error) {
                         failure = decoder.errorString();
                         loop.quit();
                     });
    decoder.start();
    loop.exec();
    decoder.stop();

    if (!pcm.isEmpty() && sourceChannels > 0) {
        const int bytesPerSample = sourceFormat == QAudioFormat::UInt8   ? 1
                                   : sourceFormat == QAudioFormat::Int16 ? 2
                                                                         : 4;
        const int frameBytes = bytesPerSample * sourceChannels;
        if (frameBytes > 0) {
            const int frames = pcm.size() / frameBytes;
            clip->sampleRate = sourceRate > 0 ? sourceRate : kTargetRate;
            clip->channels = 2;
            clip->samples.assign(static_cast<size_t>(frames) * 2, 0.0f);
            for (int frame = 0; frame < frames; ++frame) {
                for (int channel = 0; channel < 2; ++channel) {
                    const int sourceChannel = channel < sourceChannels ? channel : 0;
                    const char *ptr = pcm.constData() + frame * frameBytes
                                      + sourceChannel * bytesPerSample;
                    float value = 0.0f;
                    if (sourceFormat == QAudioFormat::UInt8) {
                        value = (static_cast<unsigned char>(*ptr) - 128) / 128.0f;
                    } else if (sourceFormat == QAudioFormat::Int16) {
                        short raw = 0;
                        std::memcpy(&raw, ptr, 2);
                        value = raw / 32768.0f;
                    } else if (sourceFormat == QAudioFormat::Int32) {
                        int raw = 0;
                        std::memcpy(&raw, ptr, 4);
                        value = static_cast<float>(raw / 2147483648.0);
                    } else {
                        std::memcpy(&value, ptr, 4);
                    }
                    clip->samples[static_cast<size_t>(frame) * 2 + channel] = value;
                }
            }
            resampleLinear(clip, kTargetRate);
            if (!clip->samples.empty()) {
                return true;
            }
        }
    }

    // 解码器失败时退回内置 WAV 解析，至少保证 WAV 文件可用。
    if (!readWavFloat(path, clip, error)) {
        if (error && !failure.isEmpty() && error->isEmpty()) {
            *error = failure;
        }
        return false;
    }
    resampleLinear(clip, kTargetRate);
    return true;
}

bool writeWav16(const QString &path, const float *samples, long long frames, int sampleRate,
                int channels, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) {
            *error = QStringLiteral("无法写入文件：%1").arg(path);
        }
        return false;
    }
    const int dataBytes = static_cast<int>(frames * channels * 2);
    auto write32 = [&file](quint32 value) {
        char raw[4];
        std::memcpy(raw, &value, 4);
        file.write(raw, 4);
    };
    auto write16 = [&file](quint16 value) {
        char raw[2];
        std::memcpy(raw, &value, 2);
        file.write(raw, 2);
    };
    file.write("RIFF", 4);
    write32(static_cast<quint32>(36 + dataBytes));
    file.write("WAVEfmt ", 8);
    write32(16);
    write16(1);
    write16(static_cast<quint16>(channels));
    write32(static_cast<quint32>(sampleRate));
    write32(static_cast<quint32>(sampleRate * channels * 2));
    write16(static_cast<quint16>(channels * 2));
    write16(16);
    file.write("data", 4);
    write32(static_cast<quint32>(dataBytes));

    std::vector<short> pcm(static_cast<size_t>(frames) * channels);
    for (long long i = 0; i < frames * channels; ++i) {
        pcm[static_cast<size_t>(i)] =
            static_cast<short>(clampSample(samples[i]) * 32767.0f);
    }
    file.write(reinterpret_cast<const char *>(pcm.data()),
               static_cast<qint64>(pcm.size() * sizeof(short)));
    file.close();
    return true;
}

bool writeMp3(const QString &path, const float *samples, long long frames, int sampleRate,
              int channels, int bitrateKbps, QString *error)
{
#ifdef Q_OS_WIN
    using Microsoft::WRL::ComPtr;
    const bool comReady = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED) == S_OK;
    const bool mfReady = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    auto cleanup = [comReady, mfReady]() {
        if (mfReady) {
            MFShutdown();
        }
        if (comReady) {
            CoUninitialize();
        }
    };
    if (!mfReady) {
        if (error) {
            *error = QStringLiteral("系统音频编码器不可用");
        }
        cleanup();
        return false;
    }

    ComPtr<IMFSinkWriter> writer;
    HRESULT hr = MFCreateSinkWriterFromURL(reinterpret_cast<LPCWSTR>(path.utf16()), nullptr,
                                           nullptr, &writer);
    if (FAILED(hr)) {
        if (error) {
            *error = QStringLiteral("创建 MP3 文件失败");
        }
        cleanup();
        return false;
    }

    ComPtr<IMFMediaType> outputType;
    MFCreateMediaType(&outputType);
    outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    outputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_MP3);
    outputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, static_cast<UINT32>(channels));
    outputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, static_cast<UINT32>(sampleRate));
    outputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                          static_cast<UINT32>(bitrateKbps * 1000 / 8));
    DWORD streamIndex = 0;
    hr = writer->AddStream(outputType.Get(), &streamIndex);
    if (FAILED(hr)) {
        if (error) {
            *error = QStringLiteral("系统不支持 MP3 编码");
        }
        cleanup();
        return false;
    }

    ComPtr<IMFMediaType> inputType;
    MFCreateMediaType(&inputType);
    inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    inputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    inputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    inputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, static_cast<UINT32>(channels));
    inputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, static_cast<UINT32>(sampleRate));
    inputType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,
                         static_cast<UINT32>(channels * 2));
    inputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                         static_cast<UINT32>(sampleRate * channels * 2));
    inputType->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    hr = writer->SetInputMediaType(streamIndex, inputType.Get(), nullptr);
    if (FAILED(hr)) {
        if (error) {
            *error = QStringLiteral("系统不支持 MP3 编码");
        }
        cleanup();
        return false;
    }

    hr = writer->BeginWriting();
    if (FAILED(hr)) {
        if (error) {
            *error = QStringLiteral("MP3 编码初始化失败");
        }
        cleanup();
        return false;
    }

    const long long blockFrames = 4410;
    long long offset = 0;
    while (offset < frames) {
        const long long count = std::min(blockFrames, frames - offset);
        const int bytes = static_cast<int>(count * channels * 2);
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(MFCreateMemoryBuffer(bytes, &buffer))) {
            break;
        }
        BYTE *target = nullptr;
        buffer->Lock(&target, nullptr, nullptr);
        short *dst = reinterpret_cast<short *>(target);
        for (long long i = 0; i < count * channels; ++i) {
            dst[i] = static_cast<short>(
                clampSample(samples[(offset * channels) + i]) * 32767.0f);
        }
        buffer->Unlock();
        buffer->SetCurrentLength(static_cast<DWORD>(bytes));

        ComPtr<IMFSample> sample;
        MFCreateSample(&sample);
        sample->AddBuffer(buffer.Get());
        const LONGLONG startTime =
            static_cast<LONGLONG>(10000000.0 * offset / sampleRate);
        const LONGLONG duration =
            static_cast<LONGLONG>(10000000.0 * count / sampleRate);
        sample->SetSampleTime(startTime);
        sample->SetSampleDuration(duration);
        if (FAILED(writer->WriteSample(streamIndex, sample.Get()))) {
            break;
        }
        offset += count;
    }

    const bool ok = SUCCEEDED(writer->Finalize());
    cleanup();
    if (!ok && error) {
        *error = QStringLiteral("MP3 写入失败");
    }
    return ok;
#else
    Q_UNUSED(path);
    Q_UNUSED(samples);
    Q_UNUSED(frames);
    Q_UNUSED(sampleRate);
    Q_UNUSED(channels);
    Q_UNUSED(bitrateKbps);
    if (error) {
        *error = QStringLiteral("当前平台不支持 MP3 导出");
    }
    return false;
#endif
}

}
