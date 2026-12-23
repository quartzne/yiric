#ifdef _WIN32

#include "yiri/runtime_dx12.hpp"

#include "errors.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace yiri::dx12 {
namespace {

std::string hr_hex(HRESULT hr) { return detail::hr_text(hr); }

const char* severity_name(D3D12_MESSAGE_SEVERITY s) {
  switch (s) {
    case D3D12_MESSAGE_SEVERITY_CORRUPTION: return "CORRUPTION";
    case D3D12_MESSAGE_SEVERITY_ERROR: return "ERROR";
    case D3D12_MESSAGE_SEVERITY_WARNING: return "WARNING";
    case D3D12_MESSAGE_SEVERITY_INFO: return "INFO";
    case D3D12_MESSAGE_SEVERITY_MESSAGE: return "MESSAGE";
  }
  return "?";
}

}

bool debug_layer_requested() {
  char* v = nullptr;
  size_t n = 0;
  if (_dupenv_s(&v, &n, "YIRI_D3D12_DEBUG") != 0 || v == nullptr) return false;
  const bool on = std::strcmp(v, "1") == 0;
  std::free(v);
  return on;
}

Status enable_debug_layer() {
  ComPtr<ID3D12Debug1> dbg;
  const HRESULT hr = D3D12GetDebugInterface(IID_PPV_ARGS(&dbg));
  if (FAILED(hr) || !dbg) {
    return Status::fail("YIRI_D3D12_DEBUG=1 but the D3D12 debug layer is not available (" +
                        hr_hex(hr) +
                        "); install the Windows optional feature \"Graphics Tools\"");
  }
  dbg->EnableDebugLayer();
  dbg->SetEnableGPUBasedValidation(TRUE);
  std::fprintf(stderr, "yiri: D3D12 debug layer and GPU-based validation on (YIRI_D3D12_DEBUG=1)\n");
  return Status::success();
}

long long debug_layer_report(const Device& device, const char* tag) {
  if (!debug_layer_requested() || !device.inner) return -1;
  ComPtr<ID3D12InfoQueue> q;
  if (FAILED(device.inner->QueryInterface(IID_PPV_ARGS(&q))) || !q) {
    std::fprintf(stderr, "%s: D3D12 debug layer: no ID3D12InfoQueue on this device\n", tag);
    return -1;
  }
  const UINT64 stored = q->GetNumStoredMessages();
  unsigned long long counts[5] = {0, 0, 0, 0, 0};
  for (UINT64 i = 0; i < stored; ++i) {
    SIZE_T len = 0;
    if (FAILED(q->GetMessage(i, nullptr, &len)) || len == 0) continue;
    std::vector<unsigned char> buf(len);
    auto* msg = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
    if (FAILED(q->GetMessage(i, msg, &len))) continue;
    const int s = static_cast<int>(msg->Severity);
    if (s >= 0 && s < 5) ++counts[s];
    std::fprintf(stderr, "%s: D3D12 %s #%d: %.*s\n", tag, severity_name(msg->Severity),
                 static_cast<int>(msg->ID), static_cast<int>(msg->DescriptionByteLength),
                 msg->pDescription ? msg->pDescription : "");
  }
  const unsigned long long dropped = q->GetNumMessagesDiscardedByMessageCountLimit();
  q->ClearStoredMessages();
  const unsigned long long counted = counts[D3D12_MESSAGE_SEVERITY_CORRUPTION] +
                                     counts[D3D12_MESSAGE_SEVERITY_ERROR] +
                                     counts[D3D12_MESSAGE_SEVERITY_WARNING] + dropped;
  std::fprintf(stderr,
               "%s: D3D12 debug layer: %llu messages (%llu corruption, %llu error, %llu warning, "
               "%llu dropped over the queue limit; %llu info not counted)\n",
               tag, counted, counts[D3D12_MESSAGE_SEVERITY_CORRUPTION],
               counts[D3D12_MESSAGE_SEVERITY_ERROR], counts[D3D12_MESSAGE_SEVERITY_WARNING],
               dropped, counts[D3D12_MESSAGE_SEVERITY_INFO] + counts[D3D12_MESSAGE_SEVERITY_MESSAGE]);
  return static_cast<long long>(counted);
}

}

#endif
