#include "yiri/manifest.hpp"
#include "json.hpp"
#include <algorithm>
#include <limits>
#include <sstream>

namespace yiri {
namespace {
std::string quote(const std::string& s) {
  static const char* const hex = "0123456789abcdef";
  std::string out;
  out.reserve(s.size() + 2);
  out.push_back('"');
  for (char c : s) {
    const auto u = static_cast<unsigned char>(c);
    if (c == '"') {
      out += "\\\"";
    } else if (c == '\\') {
      out += "\\\\";
    } else if (c == '\n') {
      out += "\\n";
    } else if (c == '\t') {
      out += "\\t";
    } else if (c == '\r') {
      out += "\\r";
    } else if (u < 0x20) {
      out += "\\u00";
      out.push_back(hex[u >> 4]);
      out.push_back(hex[u & 0xF]);
    } else {
      out.push_back(c);
    }
  }
  out.push_back('"');
  return out;
}

const json::Json* get(const json::Json::Members& o, const char* key) {
  return o.find(key);
}

bool parse_numthreads(const json::Json::Members& obj,
                      std::array<uint32_t, 3>& out, std::string& err) {
  auto* nt = get(obj, "numthreads");
  if (!nt) {
    err = "kernel is missing `numthreads`";
    return false;
  }
  const std::vector<json::Json>* arr = nullptr;
  if (!nt->as_array(arr, err)) return false;
  if (arr->size() != 3) {
    err = "numthreads must be [x, y, z]";
    return false;
  }
  for (size_t i = 0; i < 3; i++) {
    uint32_t v = 0;
    if (!(*arr)[i].as_u32(v, err)) return false;
    if (v == 0) {
      err = "numthreads components must be positive";
      return false;
    }
    out[i] = v;
  }
  return true;
}

bool opt_str(const json::Json::Members& obj, const char* key,
             std::optional<std::string>& out, std::string& err) {
  auto* v = get(obj, key);
  if (!v) {
    out.reset();
    return true;
  }
  const std::string* s = nullptr;
  if (!v->as_str(s, err)) return false;
  out = *s;
  return true;
}

bool opt_u32(const json::Json::Members& obj, const char* key,
             std::optional<uint32_t>& out, std::string& err) {
  auto* v = get(obj, key);
  if (!v) {
    out.reset();
    return true;
  }
  uint32_t n = 0;
  if (!v->as_u32(n, err)) return false;
  out = n;
  return true;
}

bool opt_u64(const json::Json::Members& obj, const char* key,
             std::optional<uint64_t>& out, std::string& err) {
  auto* v = get(obj, key);
  if (!v) {
    out.reset();
    return true;
  }
  uint64_t n = 0;
  if (!v->as_u64(n, err)) return false;
  out = n;
  return true;
}

bool opt_bool(const json::Json::Members& obj, const char* key, bool def,
              bool& out, std::string& err) {
  auto* v = get(obj, key);
  if (!v) {
    out = def;
    return true;
  }
  return v->as_bool(out, err);
}

bool parse_kernel(const json::Json& v, KernelManifest& k, std::string& err) {
  const json::Json::Members* obj = nullptr;
  if (!v.as_object(obj, err)) return false;

  auto* name_v = get(*obj, "name");
  if (!name_v) {
    err = "kernel is missing `name`";
    return false;
  }
  const std::string* name = nullptr;
  if (!name_v->as_str(name, err)) return false;
  k.name = *name;

  if (auto* sch = get(*obj, "schedule")) {
    const std::string* s = nullptr;
    if (!sch->as_str(s, err)) return false;
    k.schedule = *s;
  } else {
    k.schedule = "megakernel";
  }

  if (!opt_bool(*obj, "fused", false, k.fused, err)) return false;
  if (!opt_str(*obj, "queue", k.queue, err)) return false;
  if (!opt_str(*obj, "sort", k.sort, err)) return false;
  if (!opt_u32(*obj, "bounces", k.bounces, err)) return false;
  if (!opt_u64(*obj, "capacity", k.capacity, err)) return false;
  if (!opt_u32(*obj, "sort_buckets", k.sort_buckets, err)) return false;
  if (!parse_numthreads(*obj, k.numthreads, err)) return false;

  auto* stages_v = get(*obj, "stages");
  if (!stages_v) {
    err = "kernel `" + k.name + "` is missing `stages`";
    return false;
  }
  const std::vector<json::Json>* stages = nullptr;
  if (!stages_v->as_array(stages, err)) return false;
  k.stages.clear();
  for (auto& st : *stages) {
    const json::Json::Members* so = nullptr;
    if (!st.as_object(so, err)) return false;
    auto* entry_v = get(*so, "entry");
    if (!entry_v) {
      err = "stage is missing `entry`";
      return false;
    }
    const std::string* entry = nullptr;
    if (!entry_v->as_str(entry, err)) return false;
    DispatchDomain dispatch = DispatchDomain::Rays;
    if (auto* d = get(*so, "dispatch")) {
      const std::string* ds = nullptr;
      if (!d->as_str(ds, err)) return false;
      if (!parse_dispatch(*ds, dispatch, err)) return false;
    }
    bool per_bounce = false;
    if (!opt_bool(*so, "per_bounce", false, per_bounce, err)) return false;
    std::optional<uint32_t> rounds;
    if (!opt_u32(*so, "rounds", rounds, err)) return false;
    k.stages.push_back(StageInfo{*entry, dispatch, per_bounce, rounds});
  }

  auto* bindings_v = get(*obj, "bindings");
  if (!bindings_v) {
    err = "kernel `" + k.name + "` is missing `bindings`";
    return false;
  }
  const std::vector<json::Json>* bindings = nullptr;
  if (!bindings_v->as_array(bindings, err)) return false;
  k.bindings.clear();
  for (auto& b : *bindings) {
    const json::Json::Members* bo = nullptr;
    if (!b.as_object(bo, err)) return false;
    BindingInfo bi;
    if (auto* slot = get(*bo, "slot")) {
      if (!slot->as_u32(bi.slot, err)) return false;
    }
    if (auto* nm = get(*bo, "name")) {
      const std::string* s = nullptr;
      if (!nm->as_str(s, err)) return false;
      bi.name = *s;
    }
    if (auto* kind = get(*bo, "kind")) {
      const std::string* s = nullptr;
      if (!kind->as_str(s, err)) return false;
      bi.kind = *s;
    } else {
      bi.kind = "buffer";
    }
    if (!opt_bool(*bo, "generated", false, bi.generated, err)) return false;
    if (!opt_u32(*bo, "stride", bi.stride, err)) return false;
    if (!opt_str(*bo, "domain", bi.domain, err)) return false;
    if (!opt_str(*bo, "format", bi.format, err)) return false;
    k.bindings.push_back(std::move(bi));
  }

  if (!k.validate(err)) return false;
  return true;
}

bool validate_push(const BindingInfo& b, bool& seen, std::string& err) {
  if (seen) {
    err = "second push binding `" + b.name + "`: a kernel has at most one";
    return false;
  }
  seen = true;
  if (b.generated) {
    err = "push binding `" + b.name + "` cannot be generated";
    return false;
  }
  if (!b.stride) {
    err = "push binding `" + b.name + "` is missing stride (its byte size)";
    return false;
  }
  if (*b.stride == 0 || *b.stride % 4 != 0 || *b.stride > MAX_PUSH_BYTES) {
    err = "push binding `" + b.name + "` has stride " + std::to_string(*b.stride) +
          "; a push block is 4.." + std::to_string(MAX_PUSH_BYTES) + " bytes in steps of 4";
    return false;
  }
  if (b.format || b.domain) {
    err = "push binding `" + b.name + "` takes no format or domain";
    return false;
  }
  return true;
}

}

bool parse_dispatch(std::string_view s, DispatchDomain& out, std::string& err) {
  if (s == "rays") {
    out = DispatchDomain::Rays;
    return true;
  }
  if (s == "queue") {
    out = DispatchDomain::Queue;
    return true;
  }
  if (s == "single") {
    out = DispatchDomain::Single;
    return true;
  }
  if (s == "extent") {
    out = DispatchDomain::Extent;
    return true;
  }
  err = "unknown dispatch `" + std::string(s) + "`";
  return false;
}

uint64_t generated_count(std::string_view domain, uint64_t ray_count, uint64_t capacity) {
  if (domain == "rays") return ray_count;
  if (domain == "queue") return capacity;
  if (domain == "indirect") return 3;
  return 1;
}

bool KernelManifest::validate(std::string& err) const {
  for (uint32_t n : numthreads) {
    if (n == 0) {
      err = "numthreads components must be positive";
      return false;
    }
  }
  if (schedule != "megakernel" && schedule != "wavefront") {
    err = "unknown schedule `" + schedule + "`";
    return false;
  }
  if (sort) {
    if (*sort != "material" && *sort != "none") {
      err = "unknown sort `" + *sort + "`";
      return false;
    }
  }
  if (sort && *sort == "none" && !fused) {
    err = "`sort` is \"none\" but `fused` is missing: compile the kernel again with a current yiric";
    return false;
  }
  if (sort_buckets) {
    if (*sort_buckets < 1 || *sort_buckets > 1024) {
      err = "sort_buckets must be in 1..=1024";
      return false;
    }
  }
  if (capacity && *capacity == 0) {
    err = "capacity must be positive";
    return false;
  }
  if (schedule == "megakernel" && stages.size() != 1) {
    err = "megakernel must have exactly one stage";
    return false;
  }
  if (sort && *sort == "none" && fused && stages.size() != 3) {
    err = "fused wavefront must have 3 stages";
    return false;
  }
  if (sort && *sort == "material" && stages.size() != 9) {
    err = "material wavefront must have 9 stages";
    return false;
  }
  bool saw_indirect = false;
  bool saw_push = false;
  std::vector<uint32_t> slots;
  slots.reserve(bindings.size());
  for (const auto& b : bindings) {
    if (b.kind == "push") {
      if (!validate_push(b, saw_push, err)) return false;
      slots.push_back(b.slot);
      continue;
    }
    if (b.kind != "accel" && b.kind != "buffer" && image_kind_dims(b.kind) == 0 &&
        b.kind != "sampler" && b.kind != "constant") {
      err = "unknown binding kind `" + b.kind + "`";
      return false;
    }
    if (b.format) {
      bool known = false;
#define YIRI_IMAGE_FORMAT(name, vk, dx) known |= *b.format == #name;
#include "yiri/image_formats.inc"
#undef YIRI_IMAGE_FORMAT
      if (!known || image_kind_dims(b.kind) == 0) {
        err = "invalid texture storage format `" + *b.format + "` for binding `" + b.name + "`";
        return false;
      }
    }
    if (b.domain) {
      const auto& d = *b.domain;
      if (d != "rays" && d != "queue" && d != "single" && d != "extent" && d != "indirect") {
        err = "unknown binding domain `" + d + "`";
        return false;
      }
      if (d == "indirect") saw_indirect = true;
    }
    if (b.generated) {
      if (!b.stride) {
        err = "generated binding `" + b.name + "` is missing stride";
        return false;
      }
      if (*b.stride == 0) {
        err = "generated binding `" + b.name + "` has stride 0";
        return false;
      }
      if (!b.domain) {
        err = "generated binding `" + b.name + "` is missing domain";
        return false;
      }
    }
    slots.push_back(b.slot);
  }
  if (sort && *sort == "material" && !saw_indirect) {
    err = "material wavefront is missing an indirect binding";
    return false;
  }
  if (sort_buckets) {
    const uint32_t want = queue_header_stride(*sort_buckets);
    for (const auto& b : bindings) {
      if (b.generated && b.name.size() >= 7 && b.name.substr(b.name.size() - 7) == "_header") {
        if (!b.stride || *b.stride < want) {
          err = "header stride is smaller than sort_buckets needs";
          return false;
        }
      }
    }
  }
  if (!slots.empty()) {
    std::vector<uint32_t> sorted = slots;
    std::sort(sorted.begin(), sorted.end());
    for (size_t i = 1; i < sorted.size(); i++) {
      if (sorted[i] == sorted[i - 1]) {
        err = "binding slots must be unique";
        return false;
      }
    }
  }
  return true;
}

static constexpr uint64_t kMaxPlannedDispatches = 1048576;

bool plan_kernel(const KernelManifest& k, const HostRequest& req, HostPlan& out, std::string& err) {
  if (!k.validate(err)) return false;
  const uint64_t group_x = k.numthreads[0];
  const uint64_t all = req.ray_count / group_x + (req.ray_count % group_x != 0);
  uint64_t part = all;
  if (k.schedule == "wavefront" && req.part_rays != 0) {
    part = std::min(all, req.part_rays / group_x + (req.part_rays % group_x != 0));
  }
  const uint64_t at_once = part < all ? part * group_x : req.ray_count;
  const uint64_t cap = k.capacity.value_or(at_once);
  const bool queued = std::any_of(k.bindings.begin(), k.bindings.end(), [](const BindingInfo& b) {
    return b.generated && b.domain && *b.domain == "queue";
  });
  if (queued && k.capacity && *k.capacity < at_once) {
    err = "kernel `" + k.name + "`: capacity is less than ray_count: its queue has room for " +
          std::to_string(*k.capacity) + " rays, and there are " + std::to_string(at_once) +
          (part < all ? " in a part of the frame" : "");
    return false;
  }
  bool needs_extent = false;
  for (const auto& st : k.stages) {
    if (st.dispatch == DispatchDomain::Extent) needs_extent = true;
  }
  if (needs_extent && (req.width == 0 || req.height == 0)) {
    err = "extent dispatch requires width and height";
    return false;
  }
  HostPlan p;
  p.kernel = k.name;
  p.schedule = k.schedule;
  p.numthreads = k.numthreads;
  for (const auto& b : k.bindings) {
    PlannedBuffer pb;
    pb.name = b.name;
    pb.slot = b.slot;
    pb.generated = b.generated;
    pb.kind = b.kind;
    pb.domain = b.domain;
    pb.stride = b.stride;
    if (b.generated) {
      const std::string domain = b.domain.value_or("single");
      pb.count = generated_count(domain, req.ray_count, cap);
      const uint64_t stride = b.stride.value_or(4);
      if (stride != 0 && pb.count > (std::numeric_limits<uint64_t>::max() / stride)) {
        err = "generated buffer `" + b.name + "` size overflows";
        return false;
      }
      pb.bytes = stride * pb.count;
    }
    if (b.kind == "push") {
      pb.count = 1;
      pb.bytes = b.stride.value_or(0);
    }
    if (!b.generated) p.required.push_back(b.name);
    p.buffers.push_back(std::move(pb));
  }
  const uint32_t bounce_n = req.bounces ? req.bounces : k.bounces.value_or(1);
  const uint64_t per_bounce = std::count_if(k.stages.begin(), k.stages.end(), [](const StageInfo& s) { return s.per_bounce; });
  if (per_bounce != 0 && bounce_n > kMaxPlannedDispatches / per_bounce) {
    err = "kernel `" + k.name + "`: " + std::to_string(bounce_n) + " bounces are " +
          std::to_string(bounce_n * per_bounce) + " dispatches, and a plan holds at most " +
          std::to_string(kMaxPlannedDispatches) + ": ask for fewer bounces, or give the bounce loop a smaller bound";
    return false;
  }
  const auto once = k.frame_order(bounce_n);
  const uint64_t parts = part < all && !once.empty() ? all / part + (all % part != 0) : 1;
  if (parts > 1 && parts > kMaxPlannedDispatches / once.size()) {
    err = "kernel `" + k.name + "`: " + std::to_string(parts) + " parts of " + std::to_string(at_once) + " rays take " +
          std::to_string(once.size()) + " dispatches each, and a plan holds at most " +
          std::to_string(kMaxPlannedDispatches) + ": ask for larger parts";
    return false;
  }
  std::vector<std::pair<std::string, uint64_t>> names;
  for (uint64_t i = 0; i < parts; ++i) {
    for (const auto& name : once) names.emplace_back(name, i * part);
  }
  for (const auto& [name, base] : names) {
    const StageInfo* st = nullptr;
    for (const auto& s : k.stages) {
      if (s.entry == name) {
        st = &s;
        break;
      }
    }
    if (!st) {
      err = "frame_order names unknown entry `" + name + "`";
      return false;
    }
    PlannedDispatch d;
    d.entry = st->entry;
    d.dispatch = st->dispatch;
    d.per_bounce = st->per_bounce;
    if (st->dispatch == DispatchDomain::Queue) {
      d.indirect = true;
    } else if (st->dispatch == DispatchDomain::Single) {
      d.groups_x = 1;
      d.groups_y = 1;
      d.groups_z = 1;
    } else if (st->dispatch == DispatchDomain::Extent) {
      d.groups_x = static_cast<uint32_t>((uint64_t{req.width} + k.numthreads[0] - 1) / k.numthreads[0]);
      d.groups_y = static_cast<uint32_t>((uint64_t{req.height} + k.numthreads[1] - 1) / k.numthreads[1]);
      d.groups_z = 1;
    } else {
      if (all > std::numeric_limits<uint32_t>::max()) {
        err = "ray_count " + std::to_string(req.ray_count) + " needs more than " +
              std::to_string(std::numeric_limits<uint32_t>::max()) + " thread groups for `" +
              st->entry + "`";
        return false;
      }
      d.groups_x = static_cast<uint32_t>(std::min(part, all - base));
      d.groups_y = 1;
      d.groups_z = 1;
      d.base_x = static_cast<uint32_t>(base);
    }
    p.sequence.push_back(std::move(d));
  }
  out = std::move(p);
  return true;
}

uint64_t part_rays_for_cache(const KernelManifest& k, uint64_t ray_count, uint64_t cache_bytes) {
  if (k.schedule != "wavefront" || k.numthreads[0] == 0) return 0;
  uint64_t per_ray = 0;
  for (const auto& b : k.bindings) {
    if (b.kind != "buffer") continue;
    if (b.generated && b.domain && *b.domain != "rays" && *b.domain != "queue") continue;
    per_ray += b.stride.value_or(4);
  }
  if (per_ray == 0) return 0;
  const uint64_t fit = cache_bytes / per_ray;
  if (fit < 65536 || ray_count / 2 < fit) return 0;
  const uint64_t parts = ray_count / fit + (ray_count % fit >= fit - fit / 2);
  const uint64_t rays = ray_count / parts + (ray_count % parts != 0);
  return (rays / k.numthreads[0] + (rays % k.numthreads[0] != 0)) * k.numthreads[0];
}

std::vector<std::string> KernelManifest::frame_order(uint32_t bounce_count) const {
  uint32_t n = std::max(bounce_count, 1u);
  std::vector<const StageInfo*> lead;
  std::vector<bool> lead_before_body;
  std::vector<const StageInfo*> body;
  for (auto& s : stages) {
    if (!s.per_bounce) {
      lead.push_back(&s);
      lead_before_body.push_back(body.empty());
    } else {
      body.push_back(&s);
    }
  }
  std::vector<std::string> out;
  if (!lead.empty()) out.push_back(lead.front()->entry);
  for (size_t j = 1; j + 1 < lead.size(); j++) {
    if (lead_before_body[j]) out.push_back(lead[j]->entry);
  }
  for (uint32_t i = 0; i < n; i++) {
    for (auto* s : body) {
      if (!s->rounds || i < *s->rounds) out.push_back(s->entry);
    }
  }
  for (size_t j = 1; j + 1 < lead.size(); j++) {
    if (!lead_before_body[j]) out.push_back(lead[j]->entry);
  }
  if (lead.size() > 1) out.push_back(lead.back()->entry);
  return out;
}

std::string Manifest::to_json() const {
  std::ostringstream s;
  s << "{\n";
  s << "  \"schema\": " << schema << ",\n";
  s << "  \"kernels\": [\n";
  for (size_t i = 0; i < kernels.size(); i++) {
    auto& k = kernels[i];
    s << "    {\n";
    s << "      \"name\": " << quote(k.name) << ",\n";
    s << "      \"schedule\": " << quote(k.schedule) << ",\n";
    s << "      \"numthreads\": [" << k.numthreads[0] << ", " << k.numthreads[1] << ", "
      << k.numthreads[2] << "],\n";
    if (k.fused) s << "      \"fused\": true,\n";
    if (k.queue) s << "      \"queue\": " << quote(*k.queue) << ",\n";
    if (k.sort) s << "      \"sort\": " << quote(*k.sort) << ",\n";
    if (k.bounces) s << "      \"bounces\": " << *k.bounces << ",\n";
    if (k.capacity) s << "      \"capacity\": " << *k.capacity << ",\n";
    if (k.sort_buckets) s << "      \"sort_buckets\": " << *k.sort_buckets << ",\n";

    s << "      \"stages\": [\n";
    for (size_t j = 0; j < k.stages.size(); j++) {
      auto& st = k.stages[j];
      s << "        { \"entry\": " << quote(st.entry) << ", \"dispatch\": " << quote(as_str(st.dispatch))
        << ", \"per_bounce\": " << (st.per_bounce ? "true" : "false");
      if (st.rounds) s << ", \"rounds\": " << *st.rounds;
      s << " }";
      s << (j + 1 == k.stages.size() ? "\n" : ",\n");
    }
    s << "      ],\n";

    s << "      \"bindings\": [\n";
    for (size_t j = 0; j < k.bindings.size(); j++) {
      auto& b = k.bindings[j];
      s << "        { \"slot\": " << b.slot << ", \"name\": " << quote(b.name)
        << ", \"kind\": " << quote(b.kind) << ", \"generated\": " << (b.generated ? "true" : "false");
      if (b.stride) s << ", \"stride\": " << *b.stride;
      if (b.domain) s << ", \"domain\": " << quote(*b.domain);
      if (b.format) s << ", \"format\": " << quote(*b.format);
      s << " }";
      s << (j + 1 == k.bindings.size() ? "\n" : ",\n");
    }
    s << "      ]\n";
    s << "    }";
    s << (i + 1 == kernels.size() ? "\n" : ",\n");
  }
  s << "  ]\n}\n";
  return s.str();
}

bool Manifest::from_json(const std::string& text, Manifest& out, std::string& err) {
  json::Json root;
  if (!json::parse(text, root, err)) return false;
  const json::Json::Members* obj = nullptr;
  if (!root.as_object(obj, err)) return false;
  auto* schema_v = get(*obj, "schema");
  if (!schema_v) {
    err = "manifest is missing `schema` (need 1)";
    return false;
  }
  uint64_t schema = 0;
  if (!schema_v->as_u64(schema, err)) return false;
  if (schema != SCHEMA_VERSION) {
    err = "unsupported manifest schema " + std::to_string(schema) + " (need " +
          std::to_string(SCHEMA_VERSION) + ")";
    return false;
  }
  auto* kernels_v = get(*obj, "kernels");
  if (!kernels_v) {
    err = "manifest is missing `kernels`";
    return false;
  }
  const std::vector<json::Json>* arr = nullptr;
  if (!kernels_v->as_array(arr, err)) return false;
  Manifest m;
  m.schema = static_cast<uint32_t>(schema);
  for (auto& k : *arr) {
    KernelManifest km;
    if (!parse_kernel(k, km, err)) return false;
    m.kernels.push_back(std::move(km));
  }
  out = std::move(m);
  return true;
}

const BindingInfo* find_push(const KernelManifest& k) {
  for (const auto& b : k.bindings) {
    if (b.kind == "push") return &b;
  }
  return nullptr;
}

}
