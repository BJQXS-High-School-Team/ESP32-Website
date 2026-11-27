#include "NaptState.h"

namespace {
bool gNapt = false;
}  // namespace

namespace NaptState {
void setEnabled(bool on) { gNapt = on; }
bool enabled() { return gNapt; }
}  // namespace NaptState
