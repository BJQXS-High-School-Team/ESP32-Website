// Runtime flag: is lwIP NAT actually armed on the soft AP?
//
// Only the `esp32-s3-napt` env can ever say yes (it is the one that compiles
// lwIP with CONFIG_LWIP_IP_FORWARD + CONFIG_LWIP_IPV4_NAPT). The plain Arduino
// env keeps it false, and /api/status reports it either way so the state can be
// checked from a browser instead of the serial console.
#pragma once

namespace NaptState {
void setEnabled(bool on);
bool enabled();
}  // namespace NaptState
