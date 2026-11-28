#pragma once
// usb_link: the C++ side of the phone-to-phone USB connection.
// On Android it talks to UsbLink.java. On desktop everything is a harmless stub.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace usb {
bool isConnected();
bool isHost();
void send(const uint8_t* data, size_t length); // queue bytes for the other phone
std::vector<uint8_t> takeIncoming();           // all bytes received since the last call
std::string status();                          // human-readable connection status
}
