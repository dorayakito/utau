/*
 * Copyright (c) 2022. YuzukiTsuru <GloomyGhost@GloomyGhost.com>.
 * This file is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License v3.0 as published by
 *  the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 * You should have received a copy of the GNU Lesser General Public License v3.0
 * along with this file. If not, see <http://www.gnu.org/licenses/>.
 */

//
// Created by gloom on 2022/5/20.
//

#ifndef TAINAH_SYNTHESIS_H
#define TAINAH_SYNTHESIS_H

#include <iostream>

#include "AudioModel/TainahAudioModel.h"

class Synthesis {
public:
    explicit Synthesis(TainahAudioModel audioModel, int x_length);

    ~Synthesis();

    double *GetWavData();

private:
    double *x = nullptr;
    int x_length = 0;

    TainahAudioModel audioModel{};

private:
    void AllocateMemory();

    void SynthesisWav() const;
};


#endif //TAINAH_SYNTHESIS_H
