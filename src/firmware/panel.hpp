// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "controller.hpp"

namespace mpk4::stock {

void drawPanel(const View& view);
void initializeLights();
void updateLights(const Controller& controller);

} // namespace mpk4::stock
