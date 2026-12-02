#pragma once

#include <stdint.h>

#include "state.h"

void sceneBegin();
void sceneDraw(uint16_t* canvas, const PetView& v, uint32_t now);
void sceneCommand(char c);
void sceneGreet();
