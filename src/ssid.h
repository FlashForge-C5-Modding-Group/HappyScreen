#ifndef __SSID_H__
#define __SSID_H__

#include <cstdio>
#include <string>

// the bytes of a network name, escaped the way WPA writes them
inline std::string ssid_encode(const std::string &text) {
  std::string encoded;
  for (const unsigned char c : text) {
    if (c == '"' || c == '\\') {
      encoded += '\\';
    }
    if (c >= 0x20 && c <= 0x7E) {
      encoded += static_cast<char>(c);
    } else {
      char hex[5];
      std::snprintf(hex, sizeof(hex), "\\x%02x", c);
      encoded += hex;
    }
  }
  return encoded;
}

#endif // __SSID_H__
