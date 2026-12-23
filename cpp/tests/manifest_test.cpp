#include "yiri/manifest.hpp"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>

namespace fs = std::filesystem;

static int g_fail = 0;

#define CHECK(cond)                                                                 \
  do {                                                                              \
    if (!(cond)) {                                                                  \
      std::cerr << "fail: " << #cond << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
      g_fail++;                                                                     \
    }                                                                               \
  } while (0)

static std::string read_file(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) return {};
  std::ostringstream os;
  os << in.rdbuf();
  return os.str();
}

static fs::path utf8_path(const char* s) {
  return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s)));
}

static std::string load_kernel_json(const char* group, const char* stem, const char* embedded) {
  fs::path here = utf8_path(__FILE__).parent_path();
  fs::path root = here.parent_path().parent_path();
  fs::path p = root / "tests" / "conformance" / "kernels" / group / stem /
               (std::string(stem) + ".yiri.json");
  auto text = read_file(p);
  if (!text.empty()) return text;
  return embedded;
}

static const char* VISIBILITY_JSON = R"({
  "schema": 1,
  "kernels": [
    {
      "name": "trace_visibility",
      "schedule": "megakernel",
      "numthreads": [64, 1, 1],
      "stages": [
        { "entry": "trace_visibility", "dispatch": "rays", "per_bounce": false }
      ],
      "bindings": [
        { "slot": 0, "name": "scene", "kind": "accel", "generated": false },
        { "slot": 1, "name": "origins", "kind": "buffer", "generated": false },
        { "slot": 2, "name": "visibility", "kind": "buffer", "generated": false }
      ]
    }
  ]
}
)";

static const char* NOSORT_JSON = R"({
  "schema": 1,
  "kernels": [
    {
      "name": "path_trace",
      "schedule": "wavefront",
      "numthreads": [64, 1, 1],
      "fused": true,
      "queue": "hits",
      "sort": "none",
      "bounces": 4,
      "stages": [
        { "entry": "path_trace_init", "dispatch": "rays", "per_bounce": false },
        { "entry": "path_trace_bounce", "dispatch": "rays", "per_bounce": true },
        { "entry": "path_trace_resolve", "dispatch": "rays", "per_bounce": false }
      ],
      "bindings": [
        { "slot": 0, "name": "scene", "kind": "accel", "generated": false },
        { "slot": 1, "name": "origins", "kind": "buffer", "generated": false },
        { "slot": 2, "name": "radiance", "kind": "buffer", "generated": false },
        { "slot": 3, "name": "material_ids", "kind": "buffer", "generated": false },
        { "slot": 4, "name": "yiri_path_trace_state", "kind": "buffer", "generated": true, "stride": 64, "domain": "rays" }
      ]
    }
  ]
}
)";

static const char* WAVEFRONT_JSON = R"({
  "schema": 1,
  "kernels": [
    {
      "name": "path_trace",
      "schedule": "wavefront",
      "numthreads": [64, 1, 1],
      "queue": "hits",
      "sort": "material",
      "bounces": 4,
      "sort_buckets": 8,
      "stages": [
        { "entry": "path_trace_init", "dispatch": "rays", "per_bounce": false },
        { "entry": "path_trace_queue_reset", "dispatch": "single", "per_bounce": true },
        { "entry": "path_trace_generate", "dispatch": "rays", "per_bounce": true },
        { "entry": "path_trace_prepare_dispatch", "dispatch": "single", "per_bounce": true },
        { "entry": "path_trace_sort_count", "dispatch": "queue", "per_bounce": true },
        { "entry": "path_trace_sort_offsets", "dispatch": "single", "per_bounce": true },
        { "entry": "path_trace_sort_scatter", "dispatch": "queue", "per_bounce": true },
        { "entry": "path_trace_shade", "dispatch": "queue", "per_bounce": true },
        { "entry": "path_trace_resolve", "dispatch": "rays", "per_bounce": false }
      ],
      "bindings": [
        { "slot": 0, "name": "scene", "kind": "accel", "generated": false },
        { "slot": 1, "name": "origins", "kind": "buffer", "generated": false },
        { "slot": 2, "name": "radiance", "kind": "buffer", "generated": false },
        { "slot": 3, "name": "material_ids", "kind": "buffer", "generated": false },
        { "slot": 4, "name": "yiri_path_trace_header", "kind": "buffer", "generated": true, "stride": 72, "domain": "single" },
        { "slot": 5, "name": "yiri_path_trace_items", "kind": "buffer", "generated": true, "stride": 32, "domain": "queue" },
        { "slot": 6, "name": "yiri_path_trace_sorted", "kind": "buffer", "generated": true, "stride": 32, "domain": "queue" },
        { "slot": 7, "name": "yiri_path_trace_state", "kind": "buffer", "generated": true, "stride": 64, "domain": "rays" },
        { "slot": 8, "name": "yiri_path_trace_dispatch", "kind": "buffer", "generated": true, "stride": 4, "domain": "indirect" }
      ]
    }
  ]
}
)";

static yiri::Manifest roundtrip(const std::string& text) {
  yiri::Manifest m;
  std::string err;
  CHECK(yiri::Manifest::from_json(text, m, err));
  if (!err.empty() && m.kernels.empty()) std::cerr << "from_json: " << err << "\n";
  yiri::Manifest again;
  std::string err2;
  CHECK(yiri::Manifest::from_json(m.to_json(), again, err2));
  CHECK(m == again);
  return m;
}

static void bench_visibility_roundtrip() {
  auto text = load_kernel_json("bench", "visibility", VISIBILITY_JSON);
  auto m = roundtrip(text);
  CHECK(m.schema == yiri::SCHEMA_VERSION);
  CHECK(!m.kernels.empty());
  auto& k = m.kernels[0];
  CHECK(k.name == "trace_visibility");
  CHECK(k.schedule == "megakernel");
  CHECK(k.numthreads[0] == 64 && k.numthreads[1] == 1 && k.numthreads[2] == 1);
  CHECK(!k.fused);
  CHECK(k.stages.size() == 1);
  auto order = k.frame_order(1);
  CHECK(order.size() == 1 && order[0] == "trace_visibility");
}

static void bench_fused_nosort_roundtrip() {
  auto text = load_kernel_json("bench", "path_trace_nosort", NOSORT_JSON);
  auto m = roundtrip(text);
  CHECK(!m.kernels.empty());
  auto& k = m.kernels[0];
  CHECK(k.fused);
  CHECK(k.sort && *k.sort == "none");
  CHECK(k.numthreads[0] == 64 && k.numthreads[1] == 1 && k.numthreads[2] == 1);
  CHECK(k.stages.size() == 3);
  auto order = k.frame_order(k.bounces.value_or(1));
  CHECK(order.size() == 6);
  CHECK(order[0] == "path_trace_init");
  CHECK(order[1] == "path_trace_bounce");
  CHECK(order[2] == "path_trace_bounce");
  CHECK(order[3] == "path_trace_bounce");
  CHECK(order[4] == "path_trace_bounce");
  CHECK(order[5] == "path_trace_resolve");
  const yiri::BindingInfo* state = nullptr;
  for (auto& b : k.bindings) {
    if (b.generated) {
      state = &b;
      break;
    }
  }
  CHECK(state && state->domain);
  CHECK(yiri::generated_count(*state->domain, 1024, 2048) == 1024);
}

static void bench_material_wavefront_roundtrip() {
  auto text = load_kernel_json("bench", "path_trace_wavefront", WAVEFRONT_JSON);
  auto m = roundtrip(text);
  CHECK(!m.kernels.empty());
  auto& k = m.kernels[0];
  CHECK(!k.fused);
  CHECK(k.sort && *k.sort == "material");
  CHECK(k.numthreads[0] == 64 && k.numthreads[1] == 1 && k.numthreads[2] == 1);
  CHECK(k.stages.size() == 9);
  size_t per = 0;
  for (auto& s : k.stages)
    if (s.per_bounce) per++;
  CHECK(per == 7);
  auto order = k.frame_order(4);
  CHECK(!order.empty() && order.front() == "path_trace_init");
  CHECK(order.back() == "path_trace_resolve");
  const bool few = k.stages[1].rounds.has_value();
  CHECK(order.size() == (few ? size_t{1 + 1 + 4 * 4 + 1} : size_t{1 + 7 * 4 + 1}));
  for (auto& s : k.stages) s.rounds.reset();
  CHECK(k.frame_order(4).size() == 1 + 7 * 4 + 1);
  CHECK(yiri::generated_count("queue", 1024, 2048) == 2048);
  CHECK(yiri::generated_count("indirect", 1024, 2048) == 3);
  CHECK(yiri::generated_count("single", 1024, 2048) == 1);
}

static void sort_none_without_fused_is_stale() {
  const char* json = R"({
  "schema": 1,
  "kernels": [
    {
      "name": "path_trace",
      "schedule": "wavefront",
      "numthreads": [64, 1, 1],
      "sort": "none",
      "stages": [
        { "entry": "path_trace_init", "dispatch": "rays", "per_bounce": false }
      ],
      "bindings": []
    }
  ]
}
)";
  yiri::Manifest m;
  std::string err;
  CHECK(!yiri::Manifest::from_json(json, m, err));
  CHECK(err.find("fused") != std::string::npos);
  CHECK(err.find("`fused` is missing") != std::string::npos);
}

static void missing_schema_is_rejected() {
  const char* json = R"({
  "kernels": [
    {
      "name": "k",
      "schedule": "megakernel",
      "numthreads": [64, 1, 1],
      "stages": [],
      "bindings": []
    }
  ]
}
)";
  yiri::Manifest m;
  std::string err;
  CHECK(!yiri::Manifest::from_json(json, m, err));
  CHECK(err.find("schema") != std::string::npos);
}

static void unsupported_schema_is_rejected() {
  const char* json = R"({
  "schema": 99,
  "kernels": [
    {
      "name": "k",
      "schedule": "megakernel",
      "numthreads": [64, 1, 1],
      "stages": [],
      "bindings": []
    }
  ]
}
)";
  yiri::Manifest m;
  std::string err;
  CHECK(!yiri::Manifest::from_json(json, m, err));
  CHECK(err.find("99") != std::string::npos);
  CHECK(err.find("need 1") != std::string::npos);
}

static void missing_numthreads_is_rejected() {
  const char* json = R"({
  "schema": 1,
  "kernels": [
    {
      "name": "k",
      "schedule": "megakernel",
      "stages": [],
      "bindings": []
    }
  ]
}
)";
  yiri::Manifest m;
  std::string err;
  CHECK(!yiri::Manifest::from_json(json, m, err));
  CHECK(err.find("numthreads") != std::string::npos);
}

static void zero_numthreads_is_rejected() {
  const char* json = R"({
  "schema": 1,
  "kernels": [
    {
      "name": "k",
      "schedule": "megakernel",
      "numthreads": [0, 1, 1],
      "stages": [],
      "bindings": []
    }
  ]
}
)";
  yiri::Manifest m;
  std::string err;
  CHECK(!yiri::Manifest::from_json(json, m, err));
  CHECK(err.find("numthreads") != std::string::npos);
}

static void planner_rejects_under_capacity() {
  auto text = load_kernel_json("bench", "path_trace_wavefront", WAVEFRONT_JSON);
  yiri::Manifest m;
  std::string err;
  CHECK(yiri::Manifest::from_json(text, m, err));
  yiri::HostRequest req;
  req.ray_count = 2048;
  m.kernels[0].capacity = 16;
  yiri::HostPlan plan;
  CHECK(!yiri::plan_kernel(m.kernels[0], req, plan, err));
  CHECK(err.find("capacity") != std::string::npos);
}

static void planner_ignores_capacity_without_a_queue() {
  auto text = load_kernel_json("bench", "path_trace_nosort", NOSORT_JSON);
  yiri::Manifest m;
  std::string err;
  CHECK(yiri::Manifest::from_json(text, m, err));
  yiri::HostRequest req;
  req.ray_count = 2048;
  yiri::HostPlan without;
  CHECK(yiri::plan_kernel(m.kernels[0], req, without, err));
  m.kernels[0].capacity = 16;
  yiri::HostPlan with;
  CHECK(yiri::plan_kernel(m.kernels[0], req, with, err));
  CHECK(with.buffers.size() == without.buffers.size());
  for (size_t i = 0; i < with.buffers.size(); i++) CHECK(with.buffers[i].bytes == without.buffers[i].bytes);
}

static void planner_matches_frame_order() {
  auto text = load_kernel_json("bench", "path_trace_nosort", NOSORT_JSON);
  yiri::Manifest m;
  std::string err;
  CHECK(yiri::Manifest::from_json(text, m, err));
  yiri::HostRequest req;
  req.ray_count = 1024;
  req.bounces = 4;
  yiri::HostPlan plan;
  CHECK(yiri::plan_kernel(m.kernels[0], req, plan, err));
  auto order = m.kernels[0].frame_order(4);
  CHECK(plan.sequence.size() == order.size());
  for (size_t i = 0; i < order.size(); i++) CHECK(plan.sequence[i].entry == order[i]);
  CHECK(!plan.required.empty());
}

static void texture_formats_roundtrip_and_validate() {
  auto m = roundtrip(VISIBILITY_JSON);
  auto& binding = m.kernels[0].bindings[2];
  binding.kind = "rwtexture2d";
  binding.format = "r16_uint";
  std::string err;
  CHECK(m.kernels[0].validate(err));
  CHECK(roundtrip(m.to_json()) == m);
  binding.format = "invented_format";
  CHECK(!m.kernels[0].validate(err));
  CHECK(err.find("texture storage format") != std::string::npos);
  binding.format = "rgba16_float";
  binding.kind = "buffer";
  CHECK(!m.kernels[0].validate(err));
}

static void texture3d_kinds_roundtrip_and_validate() {
  auto m = roundtrip(VISIBILITY_JSON);
  auto& binding = m.kernels[0].bindings[2];
  std::string err;
  binding.kind = "texture3d";
  binding.format = "rgba16_float";
  CHECK(m.kernels[0].validate(err));
  CHECK(roundtrip(m.to_json()) == m);
  binding.kind = "rwtexture3d";
  binding.format = "r32_float";
  CHECK(m.kernels[0].validate(err));
  CHECK(roundtrip(m.to_json()) == m);
  binding.format.reset();
  CHECK(m.kernels[0].validate(err));
  binding.format = "invented_format";
  CHECK(!m.kernels[0].validate(err));
  CHECK(err.find("texture storage format") != std::string::npos);
  binding.format.reset();
  binding.kind = "texture4d";
  CHECK(!m.kernels[0].validate(err));
  CHECK(err.find("texture4d") != std::string::npos);
  CHECK(yiri::image_kind_dims("texture2d") == 2 && yiri::image_kind_dims("rwtexture2d") == 2);
  CHECK(yiri::image_kind_dims("texture3d") == 3 && yiri::image_kind_dims("rwtexture3d") == 3);
  CHECK(yiri::image_kind_dims("buffer") == 0 && yiri::image_kind_dims("sampler") == 0);
  CHECK(yiri::image_kind_storage("rwtexture3d") && !yiri::image_kind_storage("texture3d"));
  yiri::HostRequest req;
  req.ray_count = 64;
  binding.kind = "texture3d";
  yiri::HostPlan plan;
  CHECK(yiri::plan_kernel(m.kernels[0], req, plan, err));
  bool required = false;
  for (auto& n : plan.required) required |= n == binding.name;
  CHECK(required);
}

static const char* PUSH_JSON = R"({
  "schema": 1,
  "kernels": [
    {
      "name": "per_dispatch",
      "schedule": "megakernel",
      "numthreads": [64, 1, 1],
      "stages": [
        { "entry": "per_dispatch", "dispatch": "rays", "per_bounce": false }
      ],
      "bindings": [
        { "slot": 0, "name": "out_buf", "kind": "buffer", "stride": 4, "generated": false },
        { "slot": 1, "name": "params", "kind": "push", "stride": 8, "generated": false }
      ]
    }
  ]
}
)";

static void push_binding_validates_and_plans() {
  auto m = roundtrip(PUSH_JSON);
  CHECK(m.kernels.size() == 1);
  const auto* p = yiri::find_push(m.kernels[0]);
  CHECK(p != nullptr);
  CHECK(p && p->name == "params" && p->slot == 1 && p->stride && *p->stride == 8);
  CHECK(roundtrip(m.to_json()) == m);

  yiri::HostRequest req;
  req.ray_count = 256;
  yiri::HostPlan plan;
  std::string err;
  CHECK(yiri::plan_kernel(m.kernels[0], req, plan, err));
  bool saw = false;
  for (const auto& b : plan.buffers) {
    if (b.kind == "push") {
      saw = true;
      CHECK(b.bytes == 8);
    }
  }
  CHECK(saw);

  auto k = m.kernels[0];
  k.bindings[1].stride.reset();
  CHECK(!k.validate(err));
  CHECK(err.find("missing stride") != std::string::npos);
  k = m.kernels[0];
  k.bindings[1].stride = yiri::MAX_PUSH_BYTES + 4;
  CHECK(!k.validate(err));
  k.bindings[1].stride = 6;
  CHECK(!k.validate(err));
  k.bindings[1].stride = yiri::MAX_PUSH_BYTES;
  CHECK(k.validate(err));
  k = m.kernels[0];
  auto second = k.bindings[1];
  second.slot = 2;
  second.name = "more";
  k.bindings.push_back(second);
  CHECK(!k.validate(err));
  CHECK(err.find("at most one") != std::string::npos);
  k = m.kernels[0];
  k.bindings[1].generated = true;
  k.bindings[1].domain = "single";
  CHECK(!k.validate(err));
  k = m.kernels[0];
  k.bindings[1].slot = 0;
  CHECK(!k.validate(err));
  CHECK(err.find("unique") != std::string::npos);
}

static yiri::KernelManifest kernel_of(const char* json) {
  yiri::Manifest m;
  std::string err;
  CHECK(yiri::Manifest::from_json(json, m, err));
  if (m.kernels.empty()) {
    std::cerr << "kernel_of: " << err << "\n";
    return {};
  }
  return m.kernels[0];
}

static void expect_invalid(const yiri::KernelManifest& k, const char* want, int line) {
  std::string err;
  if (k.validate(err)) {
    std::cerr << "fail: validate accepted a manifest that should fail with `" << want << "` ("
              << __FILE__ << ":" << line << ")\n";
    g_fail++;
  } else if (err.find(want) == std::string::npos) {
    std::cerr << "fail: error `" << err << "` lacks `" << want << "` (" << __FILE__ << ":" << line
              << ")\n";
    g_fail++;
  }
}
#define EXPECT_INVALID(k, want) expect_invalid((k), (want), __LINE__)

static yiri::BindingInfo* binding_named(yiri::KernelManifest& k, const std::string& name) {
  for (auto& b : k.bindings)
    if (b.name == name) return &b;
  return nullptr;
}

static void validate_rejects_each_rule() {
  std::string err;
  const auto vis = kernel_of(VISIBILITY_JSON);
  const auto nosort = kernel_of(NOSORT_JSON);
  const auto wave = kernel_of(WAVEFRONT_JSON);
  const auto push = kernel_of(PUSH_JSON);
  CHECK(vis.validate(err) && nosort.validate(err) && wave.validate(err) && push.validate(err));

  auto k = vis;
  k.schedule = "hybrid";
  EXPECT_INVALID(k, "unknown schedule");

  k = nosort;
  k.sort = "radix";
  EXPECT_INVALID(k, "unknown sort");

  k = wave;
  k.sort_buckets = 0;
  EXPECT_INVALID(k, "sort_buckets must be in 1..=1024");
  k.sort_buckets = 1025;
  EXPECT_INVALID(k, "sort_buckets must be in 1..=1024");

  k = wave;
  k.capacity = 0;
  EXPECT_INVALID(k, "capacity must be positive");

  k = vis;
  auto second = k.stages[0];
  second.entry = "second";
  k.stages.push_back(second);
  EXPECT_INVALID(k, "megakernel must have exactly one stage");
  k.stages.clear();
  EXPECT_INVALID(k, "megakernel must have exactly one stage");

  k = nosort;
  k.stages.pop_back();
  EXPECT_INVALID(k, "fused wavefront must have 3 stages");

  k = wave;
  k.stages.pop_back();
  EXPECT_INVALID(k, "material wavefront must have 9 stages");

  k = vis;
  k.bindings[1].domain = "tiles";
  EXPECT_INVALID(k, "unknown binding domain");

  k = nosort;
  binding_named(k, "yiri_path_trace_state")->stride.reset();
  EXPECT_INVALID(k, "is missing stride");
  k = nosort;
  binding_named(k, "yiri_path_trace_state")->stride = 0;
  EXPECT_INVALID(k, "has stride 0");
  k = nosort;
  binding_named(k, "yiri_path_trace_state")->domain.reset();
  EXPECT_INVALID(k, "is missing domain");

  k = wave;
  k.bindings.erase(k.bindings.begin() + 8);
  EXPECT_INVALID(k, "missing an indirect binding");

  k = wave;
  binding_named(k, "yiri_path_trace_header")->stride = yiri::queue_header_stride(8) - 1;
  EXPECT_INVALID(k, "header stride is smaller than sort_buckets needs");
  binding_named(k, "yiri_path_trace_header")->stride = yiri::queue_header_stride(8) + 8;
  CHECK(k.validate(err));

  k = push;
  k.bindings[1].format = "r32_float";
  EXPECT_INVALID(k, "takes no format or domain");
  k = push;
  k.bindings[1].domain = "single";
  EXPECT_INVALID(k, "takes no format or domain");
}

static void missing_stages_or_bindings_names_the_kernel() {
  const char* no_stages = R"({
  "schema": 1,
  "kernels": [ { "name": "k_nostages", "numthreads": [64, 1, 1], "bindings": [] } ]
}
)";
  yiri::Manifest m;
  std::string err;
  CHECK(!yiri::Manifest::from_json(no_stages, m, err));
  CHECK(err.find("k_nostages") != std::string::npos);
  CHECK(err.find("missing `stages`") != std::string::npos);
  const char* no_bindings = R"({
  "schema": 1,
  "kernels": [ {
    "name": "k_nobindings",
    "numthreads": [64, 1, 1],
    "stages": [ { "entry": "k_nobindings", "dispatch": "rays", "per_bounce": false } ]
  } ]
}
)";
  CHECK(!yiri::Manifest::from_json(no_bindings, m, err));
  CHECK(err.find("k_nobindings") != std::string::npos);
  CHECK(err.find("missing `bindings`") != std::string::npos);
}

static void to_json_escapes_control_bytes() {
  auto m = roundtrip(VISIBILITY_JSON);
  m.kernels[0].bindings[0].name = "tab\there";
  m.kernels[0].bindings[1].name = "cr\rlf\n";
  m.kernels[0].bindings[2].name = std::string("ctl\x01\x1f") + '\0' + "end";
  const std::string text = m.to_json();
  CHECK(text.find("tab\\there") != std::string::npos);
  CHECK(text.find("cr\\rlf\\n") != std::string::npos);
  CHECK(text.find("ctl\\u0001\\u001f\\u0000end") != std::string::npos);
  yiri::Manifest again;
  std::string err;
  CHECK(yiri::Manifest::from_json(text, again, err));
  CHECK(again == m);
}

static std::string manifest_named(const std::string& name_json) {
  return R"({"schema": 1, "kernels": [{"name": )" + name_json +
         R"(, "numthreads": [64, 1, 1], "stages": [{"entry": "k", "dispatch": "rays", "per_bounce": false}], "bindings": []}]})";
}

static std::string parsed_name(const std::string& name_json, bool& ok, std::string& err) {
  yiri::Manifest m;
  ok = yiri::Manifest::from_json(manifest_named(name_json), m, err) && !m.kernels.empty();
  return ok ? m.kernels[0].name : std::string();
}

static void json_reads_standard_escapes() {
  bool ok = false;
  std::string err;
  std::string got = parsed_name("\"a\\/b\\bc\\fd\"", ok, err);
  CHECK(ok && got == "a/b\bc\fd");
  got = parsed_name("\"caf\\u00e9\"", ok, err);
  CHECK(ok && got == "caf\xC3\xA9");
  got = parsed_name("\"\\u0041\\u4e2d\"", ok, err);
  CHECK(ok && got == "A\xE4\xB8\xAD");
  got = parsed_name("\"\\ud83d\\ude00\"", ok, err);
  CHECK(ok && got == "\xF0\x9F\x98\x80");
  parsed_name("\"\\ud83d\"", ok, err);
  CHECK(!ok && err.find("surrogate") != std::string::npos);
  parsed_name("\"\\ude00x\"", ok, err);
  CHECK(!ok && err.find("surrogate") != std::string::npos);
  parsed_name("\"\\u00g0\"", ok, err);
  CHECK(!ok && err.find("hex") != std::string::npos);
}

static void json_utf8_lead_byte_does_not_swallow() {
  bool ok = false;
  std::string err;
  CHECK(parsed_name(std::string("\"k") + "\xE9" + "\"", ok, err) == "k\xE9" && ok);
  CHECK(parsed_name(std::string("\"k") + "\xF0\x9F" + "\"", ok, err) == "k\xF0\x9F" && ok);
  CHECK(parsed_name(std::string("\"") + "\xE9" + "\\n\"", ok, err) == "\xE9\n" && ok);
  CHECK(parsed_name(std::string("\"") + "\xED\x95\x9C" + "\"", ok, err) == "\xED\x95\x9C" && ok);
  CHECK(parsed_name(std::string("\"") + "\xC0\xAF" + "x" + "\x80" + "\"", ok, err) ==
            std::string("\xC0\xAF") + "x" + "\x80" &&
        ok);
  parsed_name(std::string("\"") + "\xE9" + "\t\"", ok, err);
  CHECK(!ok && err.find("control character") != std::string::npos);
}

static void json_nesting_is_bounded() {
  auto with_extra = [](size_t depth) {
    return R"({"schema": 1, "x_extra": )" + std::string(depth, '[') + std::string(depth, ']') +
           R"(, "kernels": []})";
  };
  yiri::Manifest m;
  std::string err;
  CHECK(!yiri::Manifest::from_json(with_extra(100000), m, err));
  CHECK(err.find("nested") != std::string::npos);
  CHECK(yiri::Manifest::from_json(with_extra(127), m, err));
  CHECK(!yiri::Manifest::from_json(with_extra(128), m, err));
  CHECK(err.find("nested") != std::string::npos);
}

static const char* EXTENT_JSON = R"({
  "schema": 1,
  "kernels": [
    {
      "name": "shade_extent",
      "schedule": "megakernel",
      "numthreads": [8, 8, 1],
      "stages": [ { "entry": "shade_extent", "dispatch": "extent", "per_bounce": false } ],
      "bindings": [ { "slot": 0, "name": "radiance", "kind": "rwtexture2d", "generated": false } ]
    }
  ]
}
)";

static void planner_group_counts_do_not_wrap() {
  const auto vis = kernel_of(VISIBILITY_JSON);
  yiri::HostRequest req;
  yiri::HostPlan plan;
  std::string err;
  req.ray_count = 1000;
  CHECK(yiri::plan_kernel(vis, req, plan, err) && plan.sequence[0].groups_x == 16);
  req.ray_count = (64ull << 32) - 64;
  CHECK(yiri::plan_kernel(vis, req, plan, err) && plan.sequence[0].groups_x == 0xFFFFFFFFu);
  req.ray_count = 64ull << 32;
  CHECK(!yiri::plan_kernel(vis, req, plan, err));
  CHECK(err.find("thread groups") != std::string::npos);
  req.ray_count = UINT64_MAX;
  CHECK(!yiri::plan_kernel(vis, req, plan, err));

  const auto ext = kernel_of(EXTENT_JSON);
  req.ray_count = 64;
  req.width = 0xFFFFFFFFu;
  req.height = 1080;
  CHECK(yiri::plan_kernel(ext, req, plan, err));
  CHECK(plan.sequence[0].groups_x == 0x20000000u && plan.sequence[0].groups_y == 135);
  req.width = 1920;
  req.height = 0xFFFFFFFFu;
  CHECK(yiri::plan_kernel(ext, req, plan, err));
  CHECK(plan.sequence[0].groups_x == 240 && plan.sequence[0].groups_y == 0x20000000u);
}

static yiri::KernelManifest staged(std::initializer_list<std::pair<const char*, bool>> list) {
  yiri::KernelManifest k;
  k.name = "w";
  k.schedule = "wavefront";
  for (const auto& [entry, per_bounce] : list)
    k.stages.push_back(yiri::StageInfo{entry, yiri::DispatchDomain::Rays, per_bounce});
  return k;
}

static bool order_is(const yiri::KernelManifest& k, uint32_t bounces,
                     std::initializer_list<const char*> want) {
  const auto got = k.frame_order(bounces);
  if (got.size() != want.size()) return false;
  size_t i = 0;
  for (const char* w : want)
    if (got[i++] != w) return false;
  return true;
}

static void frame_order_keeps_every_stage() {
  std::string err;
  const auto k1 = staged({{"a", false}, {"b", false}, {"c", true}, {"d", false}});
  CHECK(k1.validate(err));
  CHECK(order_is(k1, 2, {"a", "b", "c", "c", "d"}));
  const auto k2 = staged({{"a", false}, {"c", true}, {"b", false}, {"d", false}});
  CHECK(order_is(k2, 2, {"a", "c", "c", "b", "d"}));
  CHECK(order_is(staged({{"a", false}, {"b", false}, {"c", false}}), 3, {"a", "b", "c"}));
  CHECK(order_is(staged({{"a", false}, {"b", false}, {"c", true}}), 2, {"a", "c", "c", "b"}));
  CHECK(order_is(staged({{"a", true}, {"b", false}}), 2, {"b", "a", "a"}));
  CHECK(order_is(staged({{"a", false}, {"c", true}, {"d", false}}), 1, {"a", "c", "d"}));
  yiri::HostRequest req;
  req.ray_count = 64;
  req.bounces = 2;
  yiri::HostPlan plan;
  CHECK(yiri::plan_kernel(k1, req, plan, err));
  CHECK(plan.sequence.size() == 5 && plan.sequence[1].entry == "b" && plan.sequence[4].entry == "d");
}

static void rounds_leaves_out_idle_stages() {
  auto k = staged({{"init", false}, {"reset", true}, {"generate", true}, {"count", true}, {"shade", true}, {"resolve", false}});
  CHECK(order_is(k, 2, {"init", "reset", "generate", "count", "shade", "reset", "generate", "count", "shade", "resolve"}));
  k.stages[1].rounds = 1;
  k.stages[3].rounds = 0;
  CHECK(order_is(k, 3, {"init", "reset", "generate", "shade", "generate", "shade", "generate", "shade", "resolve"}));
  CHECK(order_is(k, 0, {"init", "reset", "generate", "shade", "resolve"}));
  std::string err;
  yiri::HostRequest req;
  req.ray_count = 64;
  req.bounces = 2;
  yiri::HostPlan plan;
  CHECK(yiri::plan_kernel(k, req, plan, err));
  CHECK(plan.sequence.size() == 7 && plan.sequence[1].entry == "reset" && plan.sequence[4].entry == "generate");
  yiri::Manifest m;
  m.kernels.push_back(k);
  const std::string text = m.to_json();
  yiri::Manifest back;
  CHECK(yiri::Manifest::from_json(text, back, err));
  CHECK(back == m);
  CHECK(back.kernels[0].stages[3].rounds == 0u && !back.kernels[0].stages[2].rounds);
  const std::string field = "\"rounds\": 1";
  const auto at = text.find(field);
  CHECK(at != std::string::npos);
  for (const char* bad : {"\"rounds\": -1", "\"rounds\": 1.5", "\"rounds\": \"1\""}) {
    std::string t = text;
    if (at != std::string::npos) t.replace(at, field.size(), bad);
    CHECK(!yiri::Manifest::from_json(t, back, err));
  }
}

static void plan_runs_a_frame_in_parts() {
  auto text = load_kernel_json("bench", "path_trace_wavefront", WAVEFRONT_JSON);
  yiri::Manifest m;
  std::string err;
  CHECK(yiri::Manifest::from_json(text, m, err));
  auto k = m.kernels[0];
  yiri::HostRequest req;
  req.ray_count = 1000;
  req.bounces = 2;
  yiri::HostPlan whole, parts;
  CHECK(yiri::plan_kernel(k, req, whole, err));
  for (const auto& d : whole.sequence) CHECK(d.base_x == 0);
  req.part_rays = 300;
  CHECK(yiri::plan_kernel(k, req, parts, err));
  const size_t n = whole.sequence.size();
  CHECK(parts.sequence.size() == 4 * n);
  if (parts.sequence.size() == 4 * n) {
    for (size_t i = 0; i < 4 * n; ++i) {
      const auto& d = parts.sequence[i];
      const auto& w = whole.sequence[i % n];
      CHECK(d.entry == w.entry && d.indirect == w.indirect);
      const bool rays = d.dispatch == yiri::DispatchDomain::Rays;
      CHECK(d.base_x == (rays ? 5 * (i / n) : 0));
      CHECK(d.groups_x == (!rays ? w.groups_x : i / n < 3 ? 5u : 1u));
    }
  }
  auto count = [](const yiri::HostPlan& p, const char* name) {
    for (const auto& b : p.buffers)
      if (b.name == name) return b.count;
    return uint64_t{0};
  };
  CHECK(count(parts, "yiri_path_trace_state") == 1000 && count(whole, "yiri_path_trace_state") == 1000);
  CHECK(count(parts, "yiri_path_trace_items") == 320 && count(whole, "yiri_path_trace_items") == 1000);
  k.capacity = 320;
  CHECK(yiri::plan_kernel(k, req, parts, err) && count(parts, "yiri_path_trace_items") == 320);
  k.capacity = 319;
  CHECK(!yiri::plan_kernel(k, req, parts, err));
  k.capacity.reset();
  for (uint64_t part : {uint64_t{961}, uint64_t{1000}, UINT64_MAX}) {
    req.part_rays = part;
    CHECK(yiri::plan_kernel(k, req, parts, err) && parts.sequence.size() == n);
  }
  req.part_rays = 64;
  req.ray_count = 0;
  CHECK(yiri::plan_kernel(k, req, parts, err) && parts.sequence.size() == n && parts.sequence[0].groups_x == 0);
  const uint64_t most = 1048576 / n;
  req.ray_count = most * 64;
  CHECK(yiri::plan_kernel(k, req, parts, err) && parts.sequence.size() == most * n);
  req.ray_count += 1;
  CHECK(!yiri::plan_kernel(k, req, parts, err) && err.find("ask for larger parts") != std::string::npos);
  req.ray_count = 64ull * 0xFFFFFFFFu;
  CHECK(!yiri::plan_kernel(k, req, parts, err));
  yiri::KernelManifest none;
  none.name = "n";
  none.schedule = "wavefront";
  CHECK(yiri::plan_kernel(none, req, parts, err) && parts.sequence.empty());
  yiri::KernelManifest mega;
  mega.name = "m";
  mega.stages.push_back({"m", yiri::DispatchDomain::Rays, false});
  req.ray_count = 1000;
  CHECK(yiri::plan_kernel(mega, req, parts, err) && parts.sequence.size() == 1 && parts.sequence[0].groups_x == 16);
}

static void part_rays_fit_the_cache() {
  yiri::KernelManifest k;
  k.schedule = "wavefront";
  auto buffer = [&k](uint32_t stride, const char* domain) {
    yiri::BindingInfo b;
    b.kind = "buffer";
    b.stride = stride;
    b.generated = domain != nullptr;
    if (domain) b.domain = domain;
    k.bindings.push_back(b);
  };
  buffer(16, nullptr);
  buffer(64, "rays");
  buffer(10, "queue");
  buffer(10, "queue");
  buffer(2048, "single");
  buffer(4, "indirect");
  const uint64_t cache = 100 * 640000;
  CHECK(yiri::part_rays_for_cache(k, 1000000, cache) == 0);
  CHECK(yiri::part_rays_for_cache(k, 1279999, cache) == 0);
  CHECK(yiri::part_rays_for_cache(k, 1280000, cache) == 640000);
  CHECK(yiri::part_rays_for_cache(k, 1500000, cache) == 750016);
  CHECK(yiri::part_rays_for_cache(k, 1600000, cache) == 533376);
  CHECK(yiri::part_rays_for_cache(k, 100000000, 100 * 65535) == 0);
  k.numthreads[0] = 0;
  CHECK(yiri::part_rays_for_cache(k, 1600000, cache) == 0);
  k.numthreads[0] = 64;
  k.schedule = "megakernel";
  CHECK(yiri::part_rays_for_cache(k, 100000000, cache) == 0);
}

int main() {
  plan_runs_a_frame_in_parts();
  part_rays_fit_the_cache();
  rounds_leaves_out_idle_stages();
  validate_rejects_each_rule();
  missing_stages_or_bindings_names_the_kernel();
  to_json_escapes_control_bytes();
  json_reads_standard_escapes();
  json_utf8_lead_byte_does_not_swallow();
  json_nesting_is_bounded();
  planner_group_counts_do_not_wrap();
  frame_order_keeps_every_stage();
  texture3d_kinds_roundtrip_and_validate();
  push_binding_validates_and_plans();
  texture_formats_roundtrip_and_validate();
  bench_visibility_roundtrip();
  bench_fused_nosort_roundtrip();
  bench_material_wavefront_roundtrip();
  sort_none_without_fused_is_stale();
  missing_schema_is_rejected();
  unsupported_schema_is_rejected();
  missing_numthreads_is_rejected();
  zero_numthreads_is_rejected();
  planner_rejects_under_capacity();
  planner_ignores_capacity_without_a_queue();
  planner_matches_frame_order();
  if (g_fail) {
    std::cerr << g_fail << " check(s) failed\n";
    return 1;
  }
  std::cout << "manifest_test: ok\n";
  return 0;
}
