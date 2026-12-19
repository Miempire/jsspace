#pragma once

#include <QString>

#include <vector>

namespace stem {

struct AudioClip {
    std::vector<float> samples;
    int sampleRate = 44100;
    int channels = 2;

    bool empty() const { return samples.empty(); }
};

bool decodeAudio(const QString &path, AudioClip *clip, QString *error);

bool writeWav16(const QString &path, const float *samples, long long frames, int sampleRate,
                int channels, QString *error);

bool writeMp3(const QString &path, const float *samples, long long frames, int sampleRate,
              int channels, int bitrateKbps, QString *error);

}
