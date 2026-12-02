#pragma once
#include <cstdint>

// Button 1 (loop button)
extern volatile bool flag_down;
extern volatile bool flag_held;

// Button 2 (effect button). flag_button2_down is set on release of a short press.
extern volatile bool flag_button2_down;
extern volatile bool flag_button2_held;

void InitButtons();
bool Button1Pressed();
bool Button1Held();
bool Button2Pressed();
bool Button2Held();
