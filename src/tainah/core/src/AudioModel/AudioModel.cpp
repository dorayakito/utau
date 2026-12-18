/*
 * Copyright (c) 2022. YuzukiTsuru <GloomyGhost@GloomyGhost.com>.
 * This file is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License v3.0 as published by
 *  the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 * You should have received a copy of the GNU Lesser General Public License v3.0
 * along with this file. If not, see <http://www.gnu.org/licenses/>.
 */

#include "AudioModel.h"
#include "WorldModule/WorldModule.h"

AudioModel::AudioModel(double *x, int x_length, int fs, const TainahConfigure &configure) : configure(configure) {
    _audioModel.x.assign(x, x + x_length);
    _audioModel.fs = fs;

    // initialize the audio model from x, x_length, fs using World Vocoder
    WorldModule model(x, x_length, _audioModel.fs, configure);
    worldPara = model.GetModule();
    InitAudioModel();
}

TainahAudioModel AudioModel::GetAudioModel() {
    return _audioModel;
}

void AudioModel::InitAudioModel() {
    _audioModel.fft_size = worldPara.fft_size;
    _audioModel.frame_period = worldPara.frame_period;

    _audioModel.f0.assign(worldPara.f0, worldPara.f0 + worldPara.f0_length);
    _audioModel.time_axis.assign(worldPara.time_axis, worldPara.time_axis + worldPara.f0_length);

    _audioModel.w_length = worldPara.fft_size / 2 + 1;

    _audioModel.spectrogram.resize(worldPara.f0_length, std::vector<double>(_audioModel.w_length));
    for (int i = 0; i < worldPara.f0_length; ++i) {
        _audioModel.spectrogram[i].assign(&(worldPara.spectrogram[i][0]), &(worldPara.spectrogram[i][_audioModel.w_length]));
    }

    _audioModel.aperiodicity.resize(worldPara.f0_length, std::vector<double>(_audioModel.w_length));
    for (int i = 0; i < worldPara.f0_length; ++i) {
        _audioModel.aperiodicity[i].assign(&(worldPara.aperiodicity[i][0]), &(worldPara.aperiodicity[i][_audioModel.w_length]));
    }
}
