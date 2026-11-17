#pragma once

// The engine's own math module: a copy of it here defined a second pg::MathModule, and the
// linker kept one of the two for every user (test_compiler then lacked the engine's functions)
#include "Helpers/mathmodule.h"
