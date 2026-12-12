// The queues' global priority (RX_VK_QUEUE_PRIORITY, RX_VK_PRESENT_QUEUE_PRIORITY, the Game queue priority row): the level's
// read, the family's gate and the refused results (device_policy.h's policy_rule); create_device (vk_main.cpp) on a made-up
// driver in each case (asked, refused, failed, unlisted, the row at Off and Low); and create_device's steps in order.
#define VK_NO_PROTOTYPES
#include "self_run.h"
#include "std_all.h"
#include <sstream>
#include "device_policy.h"
using namespace mkwvk;
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  std::printf("LOG ");
  std::vprintf(fmt, ap);
  std::printf("\n");
  va_end(ap);
}
struct Dev {
  VkInstance instance = nullptr;
  VkPhysicalDevice physical = nullptr;
  VkDevice device = nullptr;
  uint32_t queue_family = 0;
  DeviceFacts facts;   // (the case's: create_device's own, frame generation at the start among them)
  DevicePolicy policy;   // (made from them by the rules, as create_device makes it)
} dev;
// (the Game queue priority row at Low, where the facts have it; none before: low followed frame generation on this PC alone)
template <class F = DeviceFacts>
void set_row(F& f, bool low) {
  if constexpr (requires(F& g) { g.game_queue_low = low; }) {
    f.game_queue_low = low;
  } else {
    (void)f, (void)low;
  }
}
bool has_extension(const std::vector<VkExtensionProperties>& all, const char* name) {
  for (const auto& e : all)
    if (!std::strcmp(e.extensionName, name)) return true;
  return false;
}
// (the made-up driver: its families, each listing low and medium, or medium alone; vkGetPhysicalDeviceQueueFamilyProperties2
// given or not; vkCreateDevice's results in turn)
uint32_t families = 3;
bool props2_given = true, lists_low = true;
std::vector<VkResult> results;
size_t creates = 0;
void VKAPI_CALL props2(VkPhysicalDevice, uint32_t* count, VkQueueFamilyProperties2* p) {
  if (!p) {
    *count = families;
    return;
  }
  for (uint32_t i = 0; i < *count; i++) {
    auto* g = (VkQueueFamilyGlobalPriorityPropertiesKHR*)p[i].pNext;
    g->priorityCount = 0;
    if (lists_low) g->priorities[g->priorityCount++] = VK_QUEUE_GLOBAL_PRIORITY_LOW_KHR;
    g->priorities[g->priorityCount++] = VK_QUEUE_GLOBAL_PRIORITY_MEDIUM_KHR;
  }
}
PFN_vkVoidFunction VKAPI_CALL get_proc(VkInstance, const char* name) {
  return props2_given && !std::strcmp(name, "vkGetPhysicalDeviceQueueFamilyProperties2") ? (PFN_vkVoidFunction)props2 : nullptr;
}
PFN_vkGetInstanceProcAddr instance_proc() { return get_proc; }
VkResult vkCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo* ci, const VkAllocationCallbacks*, VkDevice*) {
  int chained = 0, ext = 0;
  for (uint32_t i = 0; i < ci->queueCreateInfoCount; i++) chained += ci->pQueueCreateInfos[i].pNext != nullptr;
  for (uint32_t i = 0; i < ci->enabledExtensionCount; i++)
    ext += !std::strcmp(ci->ppEnabledExtensionNames[i], VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME) ||
         !std::strcmp(ci->ppEnabledExtensionNames[i], VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME);
  std::printf("CREATE chained %d ext %d\n", chained, ext);
  return creates < results.size() ? results[creates++] : VK_SUCCESS;
}
void put(const char* name, const char* value) {
#ifdef _WIN32
  _putenv_s(name, value ? value : "");
#else
  value ? setenv(name, value, 1) : unsetenv(name);
#endif
}
void make(const std::vector<const char*>& names, uint32_t compute_family) {
  std::vector<VkExtensionProperties> exts;
  for (const char* n : names) {
    VkExtensionProperties e{};
    std::snprintf(e.extensionName, sizeof e.extensionName, "%s", n);
    exts.push_back(e);
  }
  std::vector<const char*> want = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
  static const float priorities[2] = {1.0f, 1.0f};
  std::vector<VkDeviceQueueCreateInfo> qs;
  for (const uint32_t family : {dev.queue_family, compute_family})
    if (family != UINT32_MAX) {
      VkDeviceQueueCreateInfo x{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
      x.queueFamilyIndex = family, x.queueCount = 1, x.pQueuePriorities = priorities;
      qs.push_back(x);
    }
  dev.policy = device_policy(dev.facts);   // (create_device's: the rules, then the switches over them)
  device_policy_env(dev.policy, dev.facts, [](const char* name) -> const char* { return getenv(name); });
  const bool gate_queue = false;   // (the present gate's queue, #3298: made above the cut, none here)
#include "cut/qp_priority.inc"
  VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  ci.queueCreateInfoCount = (uint32_t)qs.size();
  ci.pQueueCreateInfos = qs.data();
  ci.enabledExtensionCount = (uint32_t)want.size();
  ci.ppEnabledExtensionNames = want.data();
#include "cut/qp_made.inc"
  std::printf("MADE %d\n", (int)made);
  std::printf("STATE level %u restart %d\n", (unsigned)dev.policy.replay_queue_priority, (int)fg_restart);
}
static int run_case(const char* name) {
  const std::string c = name;
  const char* const KHR = VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME;
  const char* const EXT = VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME;
  put("RX_VK_QUEUE_PRIORITY", "low");
  put("RX_VK_PRESENT_QUEUE_PRIORITY", nullptr);
  if (c == "refused_not_permitted") results = {VK_ERROR_NOT_PERMITTED_KHR}, make({KHR}, 1);
  else if (c == "refused_initialization") results = {VK_ERROR_INITIALIZATION_FAILED}, make({KHR}, 1);
  else if (c == "failed_other") results = {VK_ERROR_OUT_OF_HOST_MEMORY}, make({KHR}, 1);
  else if (c == "unread_no_call") props2_given = false, make({KHR}, 1);
  else if (c == "unread_family") dev.queue_family = 5, make({KHR}, UINT32_MAX);   // (the driver gives 3 families)
  else if (c == "unlisted_ext") make({EXT}, 1);
  else if (c == "made_no_own_queue") make({KHR}, UINT32_MAX);
  else if (c == "made_own_queue") put("RX_VK_PRESENT_QUEUE_PRIORITY", "medium"), make({KHR}, 1);
  else {   // (NVIDIA's driver on Windows, the switch unset, frame generation at the start by the case; the Game queue
       // priority row at Off, default_*, or at Low, low_*)
    put("RX_VK_QUEUE_PRIORITY", nullptr);
    put("RX_VK_FRAMEGEN", nullptr);
    put("HOS_HEADLESS", nullptr);
    dev.facts.windows = true, dev.facts.driver_id = VK_DRIVER_ID_NVIDIA_PROPRIETARY, dev.facts.framegen = 2;
    set_row(dev.facts, c.rfind("low_", 0) == 0);
    const std::string d = c.substr(c.find('_') + 1);
    if (d == "fg") make({KHR}, UINT32_MAX);
    else if (d == "fg_refused") results = {VK_ERROR_NOT_PERMITTED_KHR}, make({KHR}, UINT32_MAX);
    else if (d == "fg_failed") results = {VK_ERROR_OUT_OF_HOST_MEMORY}, make({KHR}, UINT32_MAX);
    else if (d == "fg_off") dev.facts.framegen = 0, make({KHR}, UINT32_MAX);
    else if (d == "fg_off_unlisted") dev.facts.framegen = 0, make({EXT}, UINT32_MAX);
    else if (d == "fg_auto") dev.facts.framegen = 1, make({KHR}, UINT32_MAX);
    else if (d == "unlisted") lists_low = false, make({KHR}, UINT32_MAX);
    else if (d == "switch_off") put("RX_VK_QUEUE_PRIORITY", "off"), make({KHR}, UINT32_MAX);
    else if (d == "switch_low") put("RX_VK_QUEUE_PRIORITY", "low"), make({KHR}, UINT32_MAX);
    else if (d == "framegen_off") put("RX_VK_FRAMEGEN", "0"), dev.facts.framegen = 0, make({KHR}, UINT32_MAX);
    else if (d == "windowless") put("HOS_HEADLESS", "1"), dev.facts.framegen = 0, make({KHR}, UINT32_MAX);
    else if (d == "amd") dev.facts.driver_id = VK_DRIVER_ID_AMD_PROPRIETARY, make({KHR}, UINT32_MAX);
    else std::printf("NO CASE %s\n", c.c_str());
  }
  return 0;
}
constexpr uint32_t LOW = 128, MEDIUM = 256, HIGH = 512, REALTIME = 1024;

TEST_CASE("a level's read, its name, the family's gate and the refused results") {
  const struct { const char* text; bool ok; long long level; } parse[] = {
      {"low", 1, LOW}, {"medium", 1, MEDIUM}, {"high", 1, HIGH}, {"realtime", 1, REALTIME},
      {"LOW", 1, LOW}, {"High", 1, HIGH}, {"RealTime", 1, REALTIME}, {" medium ", 1, MEDIUM}, {"\tlow\r\n", 1, LOW},
      {"0", 1, 0}, {"off", 1, 0}, {"OFF", 1, 0}, {"false", 1, 0}, {"no", 1, 0}, {"", 0, -1}, {nullptr, 0, -1},
      {"lo", 0, -1}, {"lowest", 0, -1}, {"real time", 0, -1}, {"1", 0, -1}, {"128", 0, -1}, {"low medium", 0, -1}, {"yes", 0, -1}};
  for (const auto& p : parse) {
    CAPTURE(p.text ? p.text : "(unset)");
    uint32_t level = 77;
    const bool ok = policy_rule::parse_queue_priority(p.text, level);
    CHECK(ok == p.ok);
    if (ok) CHECK(level == p.level);
  }
  const std::pair<uint32_t, const char*> names[] = {{0, "none"}, {LOW, "low"}, {MEDIUM, "medium"}, {HIGH, "high"}, {REALTIME, "realtime"}, {99, "?"}};
  for (const auto& [level, name] : names) CHECK(std::string(policy_rule::queue_priority_name(level)) == name);
  struct Listed { uint32_t level; bool given; std::vector<uint32_t> list; uint32_t count; bool ok; };
  std::vector<uint32_t> sixteen(16, MEDIUM);
  sixteen.push_back(HIGH);
  const Listed listed[] = {{LOW, false, {}, 0, 1}, {REALTIME, false, {}, 0, 1},   // (no list: asked unlisted)
                           {LOW, true, {LOW, MEDIUM}, 2, 1}, {MEDIUM, true, {LOW, MEDIUM}, 2, 1},   // (an RTX 4090's families)
                           {HIGH, true, {LOW, MEDIUM}, 2, 0}, {REALTIME, true, {LOW, MEDIUM}, 2, 0},
                           {MEDIUM, true, {LOW, MEDIUM}, 1, 0},   // (the count read, no further)
                           {LOW, true, {}, 0, 0}, {REALTIME, true, {LOW, MEDIUM, HIGH, REALTIME}, 4, 1},
                           {HIGH, true, sixteen, 17, 0}};   // (no further than the list's 16 places)
  for (const auto& l : listed) {
    CAPTURE(l.level);
    CAPTURE(l.count);
    VkQueueGlobalPriorityKHR room[17]{};
    for (size_t i = 0; i < l.list.size(); i++) room[i] = (VkQueueGlobalPriorityKHR)l.list[i];
    CHECK(policy_rule::queue_priority_listed(l.level, l.given ? room : nullptr, l.count) == l.ok);
  }
  const std::pair<VkResult, bool> refused[] = {{VK_ERROR_NOT_PERMITTED_KHR, 1}, {VK_ERROR_INITIALIZATION_FAILED, 1},
      {VK_ERROR_OUT_OF_HOST_MEMORY, 0}, {VK_ERROR_OUT_OF_DEVICE_MEMORY, 0}, {VK_ERROR_DEVICE_LOST, 0},
      {VK_ERROR_EXTENSION_NOT_PRESENT, 0}, {VK_ERROR_FEATURE_NOT_PRESENT, 0}, {VK_ERROR_TOO_MANY_OBJECTS, 0}, {VK_ERROR_UNKNOWN, 0}};
  for (const auto& [r, ok] : refused) CHECK(policy_rule::queue_priority_refused(r) == ok);
}
struct Run { std::vector<std::string> logs, creates; std::string made, state; };
static Run run(const char* c) {
  const SelfRun r = run_self(c);
  CHECK(r.status == 0);
  Run o;
  std::stringstream in(r.out);
  for (std::string l; std::getline(in, l);) {
    if (l.rfind("LOG ", 0) == 0) o.logs.push_back(l.substr(4));
    if (l.rfind("CREATE ", 0) == 0) o.creates.push_back(l);
    if (l.rfind("MADE ", 0) == 0) o.made += l;
    if (l.rfind("STATE ", 0) == 0) o.state += l.substr(6);
    CHECK(l.rfind("NO CASE", 0) != 0);
  }
  return o;
}
static std::vector<std::string> said(const Run& r, std::initializer_list<const char*> any) {
  std::vector<std::string> v;
  for (auto& l : r.logs)
    for (const char* a : any) if (l.find(a) != std::string::npos) { v.push_back(l); break; }
  return v;
}
using L = std::vector<std::string>;
const L kRetry = {"CREATE chained 1 ext 1", "CREATE chained 0 ext 0"}, kAsked = {"CREATE chained 1 ext 1"}, kNone = {"CREATE chained 0 ext 0"};
const std::string kFailed = "vk: vkCreateDevice failed (VkResult -1) with the global priority asked: made again without it, the cause may be another";
const std::string kMadeLow = "vk: the device was made with the queues' global priority asked (VK_KHR_global_priority; the replay's low, "
                             "the presents on the replay's queue (none of their own))";

TEST_CASE("create_device asks, says and makes again by the rules") {
  for (const auto& [c, result] : {std::pair{"refused_not_permitted", -1000174001}, {"refused_initialization", -3}}) {
    CAPTURE(c);
    const Run r = run(c);   // (said refused, made again without the level nor its extension)
    CHECK(said(r, {"vkCreateDevice"}) == L{"vk: vkCreateDevice refused the queues' global priority (VkResult " + std::to_string(result) + "): made again without it"});
    CHECK(r.creates == kRetry);
    CHECK(r.made == "MADE 0");
    CHECK(r.state == "level 0 restart 0");
  }
  Run r = run("failed_other");   // (failed otherwise: not said refused)
  CHECK(said(r, {"vkCreateDevice", "global priority asked"}) == L{kFailed});
  CHECK(r.creates == kRetry);
  CHECK(r.made == "MADE 0");
  CHECK(r.state == "level 0 restart 0");
  for (const auto& [c, family] : {std::pair{"unread_no_call", 0}, {"unread_family", 5}}) {
    CAPTURE(c);
    r = run(c);   // (a list said given but none read: asked unlisted)
    CHECK(said(r, {"vk: global priority low for the replay's queue"}) ==
          L{"vk: global priority low for the replay's queue (family " + std::to_string(family) +
            ", by its switch): no list of the family's levels could be read; asked unlisted"});
    REQUIRE(!r.creates.empty());
    CHECK(r.creates[0] == kAsked[0]);
  }
  r = run("unlisted_ext");
  CHECK(said(r, {"vk: global priority low for the replay's queue"}) ==
        L{"vk: global priority low for the replay's queue (family 0, by its switch): the driver gives no list of the family's levels "
          "(no VK_KHR_global_priority nor VK_EXT_global_priority_query); asked unlisted"});
  REQUIRE(!r.creates.empty());
  CHECK(r.creates[0] == kAsked[0]);
  r = run("made_no_own_queue");
  CHECK(said(r, {"vk: the device was made"}) == L{kMadeLow});
  CHECK(r.made == "MADE 0");
  CHECK(r.state == "level 128 restart 0");
  r = run("made_own_queue");
  CHECK(said(r, {"vk: the device was made"}) == L{"vk: the device was made with the queues' global priority asked "
                                                   "(VK_KHR_global_priority; the replay's low, the presents' own medium)"});
  CHECK(r.made == "MADE 0");
}

TEST_CASE("NVIDIA on Windows: the Game queue priority row at Off (default) and at Low") {
  const std::string def = "vk: global priority low for the replay's queue (family 0, by the Game queue priority row at Low with frame "
                          "generation at 2x or more): ";
  const std::string sw = "vk: global priority low for the replay's queue (family 0, by its switch): the family lists low/medium";
  const std::string why = "vk: the Game queue priority row is at Low, but ";
  const std::string why_switch = why + "RX_VK_QUEUE_PRIORITY is set: it chooses the replay's queue's global priority for this run";
  const std::string why_driver = why + "the driver is not NVIDIA's on Windows, where it was measured: no global priority asked for the replay's queue";
  const std::string why_fg = why + "frame generation is kept off for this run (RX_VK_FRAMEGEN=0, or no window): no global priority asked for the replay's queue";
  const std::string restart = "; turning frame generation on or off in the menu takes a restart";
  const std::string unasked = "not asked: frame generation is not at a fixed multiplier (2x or more) at the start";
  const std::string refused = "vk: vkCreateDevice refused the queues' global priority (VkResult -1000174001): made again without it";
  const std::string unlisted = "the driver gives no list of the family's levels (no VK_KHR_global_priority nor VK_EXT_global_priority_query); unlisted, ";
  struct Case { const char* c; L said; L creates; int level, row; };
  std::vector<Case> cases;
  for (const char* c : {"default_fg", "default_fg_off", "default_fg_auto", "default_unlisted", "default_switch_off",
                        "default_framegen_off", "default_windowless", "default_amd"})
    cases.push_back({c, {}, kNone, 0, 0});   // (the row at Off: nothing asked, nothing said, no restart, as on main)
  cases.insert(cases.end(), {
      {"default_switch_low", {sw, kMadeLow}, kAsked, 128, 0},
      {"low_fg", {def + "the family lists low/medium" + restart, kMadeLow}, kAsked, 128, 1},
      {"low_fg_refused", {def + "the family lists low/medium" + restart, refused}, kRetry, 0, 0},
      {"low_fg_failed", {def + "the family lists low/medium" + restart, kFailed}, kRetry, 0, 0},
      {"low_fg_off", {def + "the family lists low/medium; " + unasked + restart}, kNone, 0, 1},
      {"low_fg_off_unlisted", {def + unlisted + unasked + restart}, kNone, 0, 1},
      {"low_fg_auto", {def + "the family lists low/medium; " + unasked + restart}, kNone, 0, 1},
      {"low_unlisted", {def + "the family lists medium; not asked"}, kNone, 0, 0},
      {"low_switch_off", {why_switch}, kNone, 0, 0},
      {"low_switch_low", {why_switch, sw, kMadeLow}, kAsked, 128, 0},
      {"low_framegen_off", {why_fg}, kNone, 0, 0},
      {"low_windowless", {why_fg}, kNone, 0, 0},
      {"low_amd", {why_driver}, kNone, 0, 0}});
  for (const Case& k : cases) {
    CAPTURE(k.c);
    const Run r = run(k.c);
    CHECK(said(r, {"global priority", "Game queue priority"}) == k.said);
    CHECK(r.creates == k.creates);
    CHECK(r.made == "MADE 0");
    CHECK(r.state == "level " + std::to_string(k.level) + " restart " + std::to_string(k.row));
  }
}
LS_SELF_MAIN(run_case)
