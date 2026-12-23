#pragma once
#ifdef _WIN32

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>

namespace yiri::dx12::detail {
inline std::string hr_text(HRESULT hr) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(static_cast<uint32_t>(hr)));
  const char* name = nullptr;
  switch (static_cast<uint32_t>(hr)) {
    case 0x80004001u: name = "E_NOTIMPL"; break;
    case 0x80004005u: name = "E_FAIL"; break;
    case 0x8007000Eu: name = "E_OUTOFMEMORY"; break;
    case 0x80070057u: name = "E_INVALIDARG"; break;
    case 0x887A0001u: name = "DXGI_ERROR_INVALID_CALL"; break;
    case 0x887A0004u: name = "DXGI_ERROR_UNSUPPORTED"; break;
    case 0x887A0005u: name = "DXGI_ERROR_DEVICE_REMOVED"; break;
    case 0x887A0006u: name = "DXGI_ERROR_DEVICE_HUNG"; break;
    case 0x887A0007u: name = "DXGI_ERROR_DEVICE_RESET"; break;
    case 0x887A0020u: name = "DXGI_ERROR_DRIVER_INTERNAL_ERROR"; break;
    case 0x887A002Du: name = "DXGI_ERROR_SDK_COMPONENT_MISSING"; break;
    case 0x887E0002u: name = "D3D12_ERROR_DRIVER_VERSION_MISMATCH"; break;
    default: break;
  }
  return name ? std::string(buf) + " (" + name + ")" : std::string(buf);
}

}

#endif
