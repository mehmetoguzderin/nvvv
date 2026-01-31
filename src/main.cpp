#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <format>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <span>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan_core.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <climits>
#include <unistd.h>
#endif

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif

#ifndef IMGUI_IMPL_VULKAN_USE_VOLK
#define IMGUI_IMPL_VULKAN_USE_VOLK
#endif

#ifndef IMGUI_IMPL_VULKAN_NO_PROTOTYPES
#define IMGUI_IMPL_VULKAN_NO_PROTOTYPES
#endif

#include <volk.h>

#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_vulkan.h>

#include <imgui.h>
#if defined(__clang__)
#pragma clang diagnostic push
#if __has_warning("-Wclang-analyzer-optin.core.EnumCastOutOfRange")
#pragma clang diagnostic ignored "-Wclang-analyzer-optin.core.EnumCastOutOfRange"
#endif
#endif
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4702)
#endif
#include <nanovdb/tools/CreatePrimitives.h>
#include <nanovdb/GridHandle.h>
#include <nanovdb/io/IO.h>

#ifndef PNANOVDB_C
#define PNANOVDB_C
#endif
#include <nanovdb/PNanoVDB.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

// NOLINTBEGIN(clang-analyzer-optin.core.EnumCastOutOfRange)

namespace {

constexpr std::string_view kProjectName{"nvvv"};

constexpr std::uint32_t kMinSwapchainImageCount = 3U;

constexpr std::uint32_t kMaxFramesInFlight = 1U;

constexpr std::size_t kReadlinkBufSize = 4096;
constexpr int kDefaultWindowX = 100;
constexpr int kDefaultWindowY = 100;
constexpr int kDefaultWindowW = 1280;
constexpr int kDefaultWindowH = 720;
constexpr int kDiscreteGpuScore = 1000;
constexpr int kIntegratedGpuScore = 500;
constexpr int kOtherGpuScore = 100;
constexpr std::uint32_t kImageDimensionDivisor = 1024U;
constexpr float kQueuePriority = 1.0F;
constexpr std::array<float, 4> kClearColor = {0.10F, 0.10F, 0.12F, 1.00F};
constexpr std::uint32_t kMaxDescriptorPerType = 1000U;

constexpr std::uint32_t kCubesPerTask = 8U;

constexpr std::uint32_t kUpperTableDim = 32U;
constexpr std::uint32_t kUpperTableSize = kUpperTableDim * kUpperTableDim * kUpperTableDim;
constexpr std::uint32_t kUpperMaskWords = kUpperTableSize / 32U;
constexpr VkDeviceSize kTaskPayloadBytes =
    16ULL + static_cast<VkDeviceSize>(kUpperMaskWords) * sizeof(std::uint32_t);
constexpr VkDeviceSize kTaskSharedBytes = static_cast<VkDeviceSize>(6ULL * 16ULL);
constexpr VkDeviceSize kTaskPayloadAndSharedBytes = kTaskPayloadBytes + kTaskSharedBytes;

constexpr float kCameraFovYDeg = 60.0F;
constexpr float kCameraNear = 0.10F;
constexpr float kCameraFar = 200.0F;

constexpr float kShadowRayTMin = 0.01F;
constexpr float kShadowRayTMax = 1000.0F;

constexpr std::size_t kStd140Alignment = 16;
constexpr std::uint32_t kInstanceMaskAll = 0xFFU;
constexpr std::uint32_t kInstanceCustomIndexMask = 0x00FFFFFFU;

[[nodiscard]] constexpr VkDeviceSize align_up(VkDeviceSize value, VkDeviceSize alignment) {
  return (alignment > 0) ? ((value + alignment - 1) / alignment) * alignment : value;
}

void log_error(std::string_view msg) {
  const std::string line = std::string(msg) + '\n';
  (void)std::fwrite(line.data(), 1, line.size(), stderr);
}

[[nodiscard]] std::filesystem::path get_executable_path() {
#ifdef _WIN32
  std::wstring buffer;
  buffer.resize(1024);

  while (true) {
    const DWORD len =
        GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (len == 0) {
      return std::filesystem::current_path();
    }
    if (len < buffer.size() - 1) {
      buffer.resize(len);
      return std::filesystem::path(buffer);
    }
    buffer.resize(buffer.size() * 2);
  }
#else
  std::array<char, kReadlinkBufSize> buf{};
  const ssize_t len = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
  if (len > 0) {
    const auto idx = static_cast<std::size_t>(len);
    if (idx < buf.size()) {
      buf.at(idx) = '\0';
      return std::filesystem::path{buf.data()};
    }
  }
  return std::filesystem::current_path();
#endif
}

[[nodiscard]] std::filesystem::path get_executable_dir() {
  const std::filesystem::path exe = get_executable_path();
  if (!exe.empty() && exe.has_parent_path()) {
    return exe.parent_path();
  }
  return std::filesystem::current_path();
}

[[nodiscard]] std::vector<std::uint32_t> read_spirv_file(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::ate | std::ios::binary);
  if (!file) {
    log_error(std::format("Failed to open SPIR-V file: {}", path.string()));
    std::abort();
  }

  const std::streamsize size = file.tellg();
  if (size <= 0) {
    log_error(std::format("SPIR-V file is empty: {}", path.string()));
    std::abort();
  }
  if ((size % static_cast<std::streamsize>(sizeof(std::uint32_t))) != 0) {
    log_error(std::format("SPIR-V file size is not a multiple of 4: {} (size={})",
                          path.string(), static_cast<long long>(size)));
    std::abort();
  }

  const auto word_count = static_cast<std::size_t>(size) / sizeof(std::uint32_t);
  std::vector<char> raw(static_cast<std::size_t>(size));
  file.seekg(0);
  file.read(raw.data(), static_cast<std::streamsize>(raw.size()));
  if (!file) {
    log_error(std::format("Failed to read SPIR-V file: {}", path.string()));
    std::abort();
  }

  std::vector<std::uint32_t> data(word_count);
  std::memcpy(data.data(), raw.data(), raw.size());

  return data;
}

void check_vk_result(const VkResult err) {
  if (err == VK_SUCCESS) {
    return;
  }
  log_error(std::format("Vulkan error: VkResult={}", static_cast<int>(err)));
  std::abort();
}

constexpr std::array<std::int32_t, 9> kSuppressedMessageIds = {
    std::bit_cast<std::int32_t>(0xe2e38b46),  // BestPractices-Arm-vkCreateSampler-lod-clamping
    std::bit_cast<std::int32_t>(0x44604b49),  // BestPractices-vkBindImageMemory-small-dedicated-allocation
    std::bit_cast<std::int32_t>(0x10b59d4b),  // BestPractices-vkBindBufferMemory-small-dedicated-allocation
    std::bit_cast<std::int32_t>(0x00a96ad8),  // BestPractices-NVIDIA-BindMemory-NoPriority
    std::bit_cast<std::int32_t>(0xde900250),  // WARNING-legacy-gpdp2 (ImGui uses vkGetPhysicalDeviceProperties)
    std::bit_cast<std::int32_t>(0xce1a412d),  // BestPractices-NVIDIA-BindPipeline-SwitchTessGeometryMesh (mesh to ImGui pipeline switch)
    std::bit_cast<std::int32_t>(0xa9f4ff68),  // BestPractices-SyncObjects-HighNumberOfFences
    std::bit_cast<std::int32_t>(0xc714b932),  // BestPractices-NVIDIA-AllocateMemory-ReuseAllocations
    std::bit_cast<std::int32_t>(0xefeb838d),  // BestPractices-Arm-vkCreateSwapchainKHR-swapchain-presentmode-not-fifo
};

VKAPI_ATTR VkBool32 VKAPI_CALL debug_utils_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT /*type*/,
    const VkDebugUtilsMessengerCallbackDataEXT* cb, void* /*user_data*/) {
  if (cb == nullptr || cb->pMessage == nullptr) {
    return VK_FALSE;
  }

  for (const auto suppressed_id : kSuppressedMessageIds) {
    if (cb->messageIdNumber == suppressed_id) {
      return VK_FALSE;
    }
  }

  const char* level = "INFO";
  if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0) {
    level = "ERROR";
  } else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) != 0) {
    level = "WARN";
  } else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT) != 0) {
    level = "VERBOSE";
  }

  log_error(std::format("[Vulkan {}] {}", level, cb->pMessage));
  return VK_FALSE;
}

void populate_debug_messenger_create_info(VkDebugUtilsMessengerCreateInfoEXT& ci) {
  ci = {};
  ci.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
  ci.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
  ci.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                   VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                   VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
  ci.pfnUserCallback = debug_utils_callback;
  ci.pUserData = nullptr;
}

[[nodiscard]] bool instance_layer_available(const char* layer_name) {
  if (layer_name == nullptr) {
    return false;
  }
  std::uint32_t count = 0;
  check_vk_result(vkEnumerateInstanceLayerProperties(&count, nullptr));
  std::vector<VkLayerProperties> props(count);
  check_vk_result(vkEnumerateInstanceLayerProperties(&count, props.data()));
  const std::string_view target{layer_name};
  return std::ranges::any_of(props, [&](const VkLayerProperties& p) {
    const auto found_len = ::strnlen(std::data(p.layerName), sizeof(p.layerName));
    const std::string_view found{std::data(p.layerName), found_len};
    return found == target;
  });
}

[[nodiscard]] bool device_extensions_supported(VkPhysicalDevice pd,
                                              const std::vector<const char*>& required) {
  std::uint32_t count = 0;
  check_vk_result(vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, nullptr));
  std::vector<VkExtensionProperties> exts(count);
  check_vk_result(vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, exts.data()));

  for (const char* req : required) {
    bool found = false;
    const std::string_view req_view{req};
    for (const auto& e : exts) {
      const auto ext_len = ::strnlen(std::data(e.extensionName), sizeof(e.extensionName));
      const std::string_view ext_name{std::data(e.extensionName), ext_len};
      if (ext_name == req_view) {
        found = true;
        break;
      }
    }
    if (!found) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] bool device_extension_available(VkPhysicalDevice pd, const char* extension) {
  if (extension == nullptr) {
    return false;
  }

  std::uint32_t count = 0;
  check_vk_result(vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, nullptr));

  std::vector<VkExtensionProperties> exts(count);
  check_vk_result(vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, exts.data()));

  const std::string_view target{extension};
  return std::ranges::any_of(exts, [&](const VkExtensionProperties& e) {
    const auto ext_len = ::strnlen(std::data(e.extensionName), sizeof(e.extensionName));
    const std::string_view ext_name{std::data(e.extensionName), ext_len};
    return ext_name == target;
  });
}

[[nodiscard]] bool surface_has_formats_and_modes(VkPhysicalDevice pd, VkSurfaceKHR surface) {
  std::uint32_t fmt_count = 0;
  std::uint32_t pm_count = 0;
  check_vk_result(vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surface, &fmt_count, nullptr));
  check_vk_result(vkGetPhysicalDeviceSurfacePresentModesKHR(pd, surface, &pm_count, nullptr));
  return (fmt_count > 0U) && (pm_count > 0U);
}

[[nodiscard]] std::optional<std::uint32_t> choose_queue_family(VkPhysicalDevice pd,
                                                               VkSurfaceKHR surface) {
  std::uint32_t q_count = 0;
  vkGetPhysicalDeviceQueueFamilyProperties2(pd, &q_count, nullptr);
  if (q_count == 0U) {
    return std::nullopt;
  }

  std::vector<VkQueueFamilyProperties2> q_props2(q_count);
  for (auto& qp : q_props2) {
    qp.sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2;
    qp.pNext = nullptr;
  }
  vkGetPhysicalDeviceQueueFamilyProperties2(pd, &q_count, q_props2.data());

  for (std::uint32_t i = 0; i < q_count; ++i) {
    const bool graphics = (q_props2[i].queueFamilyProperties.queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
    if (!graphics) {
      continue;
    }
    VkBool32 present = VK_FALSE;
    check_vk_result(vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, surface, &present));
    if (present == VK_TRUE) {
      return i;
    }
  }

  return std::nullopt;
}

[[nodiscard]] std::optional<std::uint32_t> choose_async_compute_queue_family(VkPhysicalDevice pd) {
  std::uint32_t q_count = 0;
  vkGetPhysicalDeviceQueueFamilyProperties2(pd, &q_count, nullptr);
  if (q_count == 0U) {
    return std::nullopt;
  }

  std::vector<VkQueueFamilyProperties2> q_props2(q_count);
  for (auto& qp : q_props2) {
    qp.sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2;
    qp.pNext = nullptr;
  }
  vkGetPhysicalDeviceQueueFamilyProperties2(pd, &q_count, q_props2.data());

  std::optional<std::uint32_t> fallback;
  for (std::uint32_t i = 0; i < q_count; ++i) {
    const VkQueueFlags flags = q_props2[i].queueFamilyProperties.queueFlags;
    const bool compute = (flags & VK_QUEUE_COMPUTE_BIT) != 0U;
    const bool graphics = (flags & VK_QUEUE_GRAPHICS_BIT) != 0U;
    if (!compute) {
      continue;
    }
    if (!graphics) {
      return i;
    }
    if (!fallback.has_value()) {
      fallback = i;
    }
  }

  return fallback;
}

[[nodiscard]] int score_physical_device(const VkPhysicalDeviceProperties& props) {
  int score = 0;
  if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
    score += kDiscreteGpuScore;
  } else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
    score += kIntegratedGpuScore;
  } else {
    score += kOtherGpuScore;
  }

  score += static_cast<int>(props.limits.maxImageDimension2D / kImageDimensionDivisor);
  return score;
}

struct PhysicalDeviceSelection {
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  std::uint32_t queue_family = 0;
  std::uint32_t compute_queue_family = 0;
  bool has_async_compute = false;
};

[[nodiscard]] std::optional<PhysicalDeviceSelection> pick_physical_device(VkInstance instance,
                                                                          VkSurfaceKHR surface) {
  std::uint32_t device_count = 0;
  check_vk_result(vkEnumeratePhysicalDevices(instance, &device_count, nullptr));
  if (device_count == 0) {
    return std::nullopt;
  }

  std::vector<VkPhysicalDevice> devices(device_count);
  check_vk_result(vkEnumeratePhysicalDevices(instance, &device_count, devices.data()));

  const std::vector<const char*> required_device_exts = {
      VK_KHR_SWAPCHAIN_EXTENSION_NAME,
      VK_EXT_MESH_SHADER_EXTENSION_NAME,
      VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
      VK_KHR_RAY_QUERY_EXTENSION_NAME,
      VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
  };

  int best_score = -1;
  PhysicalDeviceSelection best{};

  for (VkPhysicalDevice pd : devices) {
    if (!device_extensions_supported(pd, required_device_exts)) {
      continue;
    }

    if (!surface_has_formats_and_modes(pd, surface)) {
      continue;
    }

    const auto chosen_qf = choose_queue_family(pd, surface);
    if (!chosen_qf.has_value()) {
      continue;
    }

    VkPhysicalDeviceProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props2.pNext = nullptr;
    vkGetPhysicalDeviceProperties2(pd, &props2);

    const int score = score_physical_device(props2.properties);

    if (score > best_score) {
      best_score = score;
      best.physical_device = pd;
      best.queue_family = chosen_qf.value();
      const auto compute_qf = choose_async_compute_queue_family(pd);
      if (compute_qf.has_value()) {
        best.compute_queue_family = compute_qf.value();
        best.has_async_compute = (best.compute_queue_family != best.queue_family);
      } else {
        best.compute_queue_family = best.queue_family;
        best.has_async_compute = false;
      }
    }
  }

  if (best.physical_device == VK_NULL_HANDLE) {
    return std::nullopt;
  }
  return best;
}

struct CameraController {
  struct FingerState {
    glm::vec2 pos_px{};
    glm::vec2 prev_px{};
  };

  enum class MouseDragMode : std::uint8_t {
    None = 0,
    Orbit = 1,
    Pan = 2,
  };

  glm::vec3 target = glm::vec3(0.0F);
  float yaw = 0.0F;
  float pitch = 0.0F;
  float distance = 16.0F;

  glm::vec3 target_goal = glm::vec3(0.0F);
  float yaw_goal = 0.0F;
  float pitch_goal = 0.0F;
  float distance_goal = 16.0F;

  glm::vec3 target_vel = glm::vec3(0.0F);
  float yaw_vel = 0.0F;
  float pitch_vel = 0.0F;
  float distance_vel = 0.0F;

  float auto_weight = 1.0F;
  float auto_weight_vel = 0.0F;
  float manual_idle_seconds = 1.0F;

  glm::vec2 mouse_rel_px = glm::vec2(0.0F);
  glm::vec2 wheel = glm::vec2(0.0F);

  bool lmb_down = false;
  bool rmb_down = false;
  bool mmb_down = false;

  bool lmb_pressed = false;
  bool rmb_pressed = false;
  bool mmb_pressed = false;

  bool lmb_released = false;
  bool rmb_released = false;
  bool mmb_released = false;

  MouseDragMode mouse_drag = MouseDragMode::None;
  std::uint8_t mouse_drag_button = 0;
  bool mouse_drag_started_on_scene = false;

  std::unordered_map<SDL_FingerID, FingerState> fingers;
  bool touch_gesture_active = false;

  SDL_Gamepad* gamepad = nullptr;
  std::optional<SDL_JoystickID> gamepad_id;

  CameraController() {
    constexpr float orbit_radius_xz = 16.0F;
    constexpr float orbit_height_factor = 0.35F;
    const float initial_pitch = std::atan(orbit_height_factor);
    const float initial_dist = orbit_radius_xz * std::sqrt(1.0F + orbit_height_factor * orbit_height_factor);

    target = glm::vec3(0.0F);
    target_goal = target;

    yaw = 0.0F;
    yaw_goal = yaw;

    pitch = initial_pitch;
    pitch_goal = pitch;

    distance = initial_dist;
    distance_goal = distance;
  }

  void shutdown() {
    if (gamepad != nullptr) {
      SDL_CloseGamepad(gamepad);
      gamepad = nullptr;
    }
    gamepad_id.reset();
  }

  void begin_frame() {
    mouse_rel_px = glm::vec2(0.0F);
    wheel = glm::vec2(0.0F);

    lmb_pressed = false;
    rmb_pressed = false;
    mmb_pressed = false;

    lmb_released = false;
    rmb_released = false;
    mmb_released = false;

    for (auto& kv : fingers) {
      kv.second.prev_px = kv.second.pos_px;
    }
  }

  void on_auto_rotate_toggled(const bool enabled) {
    if (enabled) {
      manual_idle_seconds = 0.5F;
    } else {
      manual_idle_seconds = 0.0F;
    }
  }

  void on_sdl_event(const SDL_Event& e, const SDL_WindowID window_id, const int fb_w,
                    const int fb_h) {
    const float fw = static_cast<float>(std::max(fb_w, 1));
    const float fh = static_cast<float>(std::max(fb_h, 1));

    switch (e.type) {
      case SDL_EVENT_MOUSE_MOTION: {
        if (e.motion.windowID == window_id) {
          mouse_rel_px.x += e.motion.xrel;
          mouse_rel_px.y += e.motion.yrel;
        }
        break;
      }
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
      case SDL_EVENT_MOUSE_BUTTON_UP: {
        if (e.button.windowID != window_id) {
          break;
        }
        const std::uint8_t button = e.button.button;
        const bool down = e.button.down;

        const auto set_btn = [&](bool& btn_down, bool& btn_pressed, bool& btn_released) {
          if (down) {
            btn_down = true;
            btn_pressed = true;
          } else {
            btn_down = false;
            btn_released = true;
          }
        };

        if (button == static_cast<std::uint8_t>(SDL_BUTTON_LEFT)) {
          set_btn(lmb_down, lmb_pressed, lmb_released);
        } else if (button == static_cast<std::uint8_t>(SDL_BUTTON_RIGHT)) {
          set_btn(rmb_down, rmb_pressed, rmb_released);
        } else if (button == static_cast<std::uint8_t>(SDL_BUTTON_MIDDLE)) {
          set_btn(mmb_down, mmb_pressed, mmb_released);
        }
        break;
      }
      case SDL_EVENT_MOUSE_WHEEL: {
        if (e.wheel.windowID != window_id) {
          break;
        }
        float wx = e.wheel.x;
        float wy = e.wheel.y;
        if (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
          wx = -wx;
          wy = -wy;
        }
        wheel.x += wx;
        wheel.y += wy;
        break;
      }
      case SDL_EVENT_FINGER_DOWN:
      case SDL_EVENT_FINGER_MOTION:
      case SDL_EVENT_FINGER_UP:
      case SDL_EVENT_FINGER_CANCELED: {
        if (e.tfinger.windowID != window_id) {
          break;
        }
        const SDL_FingerID fid = e.tfinger.fingerID;
        const glm::vec2 pos = glm::vec2(e.tfinger.x * fw, e.tfinger.y * fh);

        if (e.type == SDL_EVENT_FINGER_DOWN) {
          FingerState st{};
          st.pos_px = pos;
          st.prev_px = pos;
          fingers[fid] = st;
        } else if (e.type == SDL_EVENT_FINGER_MOTION) {
          auto it = fingers.find(fid);
          if (it != fingers.end()) {
            it->second.pos_px = pos;
          } else {
            FingerState st{};
            st.pos_px = pos;
            st.prev_px = pos;
            fingers[fid] = st;
          }
        } else {
          (void)fingers.erase(fid);
          if (fingers.empty()) {
            touch_gesture_active = false;
          }
        }
        break;
      }
      default:
        break;
    }
  }

  [[nodiscard]] static float clamp_pitch_rad(const float p) {
    constexpr float kEps = 0.001F;
    const float limit = (0.5F * std::numbers::pi_v<float>) - kEps;
    return std::clamp(p, -limit, limit);
  }

  [[nodiscard]] static float remap_deadzone(const float v, const float deadzone) {
    const float a = std::abs(v);
    if (a <= deadzone) {
      return 0.0F;
    }
    const float sign = (v < 0.0F) ? -1.0F : 1.0F;
    const float t = (a - deadzone) / (1.0F - deadzone);
    return sign * std::clamp(t, 0.0F, 1.0F);
  }

  [[nodiscard]] static float cubic_response(const float v) {
    return v * v * v;
  }

  static void spring_scalar(float& x, float& v, const float goal, const float halflife,
                            const float dt) {
    const float hl = std::max(halflife, 1e-5F);
    const float y = std::numbers::ln2_v<float> / hl;
    const float j0 = x - goal;
    const float j1 = v + j0 * y;
    const float e = std::exp(-y * dt);
    x = (e * (j0 + j1 * dt)) + goal;
    v = e * (v - j1 * y * dt);
  }

  static void spring_vec3(glm::vec3& x, glm::vec3& v, const glm::vec3& goal, const float halflife,
                          const float dt) {
    spring_scalar(x.x, v.x, goal.x, halflife, dt);
    spring_scalar(x.y, v.y, goal.y, halflife, dt);
    spring_scalar(x.z, v.z, goal.z, halflife, dt);
  }

  void ensure_gamepad_opened() {
    if (gamepad != nullptr) {
      if (!SDL_GamepadConnected(gamepad)) {
        SDL_CloseGamepad(gamepad);
        gamepad = nullptr;
        gamepad_id.reset();
      } else {
        return;
      }
    }

    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (ids == nullptr || count <= 0) {
      if (ids != nullptr) {
        SDL_free(ids);
      }
      return;
    }
    const SDL_JoystickID first = ids[0];
    SDL_free(ids);

    SDL_Gamepad* pad = SDL_OpenGamepad(first);
    if (pad == nullptr) {
      return;
    }
    gamepad = pad;
    gamepad_id = first;
  }

  [[nodiscard]] static float normalize_stick_axis(const Sint16 v) {
    constexpr float kStickAxisPositiveDenominator = 32767.0F;
    constexpr float kStickAxisNegativeDenominator = 32768.0F;

    if (v >= 0) {
      return static_cast<float>(v) / kStickAxisPositiveDenominator;
    }
    return static_cast<float>(v) / kStickAxisNegativeDenominator;
  }

  [[nodiscard]] static float normalize_trigger_axis(const Sint16 v) {
    constexpr float kTriggerAxisMax = 32767.0F;
    const float f = static_cast<float>(v) / kTriggerAxisMax;
    return std::clamp(f, 0.0F, 1.0F);
  }

  void update(const float dt_in, const int fb_w, const int fb_h, const ImGuiIO& io,
              const bool auto_rotate_enabled) {
    const float dt = std::clamp(dt_in, 1.0F / 10000.0F, 1.0F / 10.0F);
    const float h = static_cast<float>(std::max(fb_h, 1));

    const bool allow_mouse_new = !io.WantCaptureMouse;
    const bool allow_keyboard = !io.WantCaptureKeyboard;
    const bool allow_gamepad = !(io.NavActive && ((io.ConfigFlags & ImGuiConfigFlags_NavEnableGamepad) != 0));

    if (mouse_drag == MouseDragMode::None) {
      if (lmb_pressed && allow_mouse_new) {
        mouse_drag_started_on_scene = true;
        mouse_drag_button = static_cast<std::uint8_t>(SDL_BUTTON_LEFT);
        mouse_drag = io.KeyShift ? MouseDragMode::Pan : MouseDragMode::Orbit;
      } else if (mmb_pressed && allow_mouse_new) {
        mouse_drag_started_on_scene = true;
        mouse_drag_button = static_cast<std::uint8_t>(SDL_BUTTON_MIDDLE);
        mouse_drag = MouseDragMode::Pan;
      } else if (rmb_pressed && allow_mouse_new) {
        mouse_drag_started_on_scene = true;
        mouse_drag_button = static_cast<std::uint8_t>(SDL_BUTTON_RIGHT);
        mouse_drag = MouseDragMode::Orbit;
      } else {
        mouse_drag_started_on_scene = false;
        mouse_drag_button = 0;
      }
    } else {
      const bool release_for_button =
          (mouse_drag_button == static_cast<std::uint8_t>(SDL_BUTTON_LEFT) && lmb_released) ||
          (mouse_drag_button == static_cast<std::uint8_t>(SDL_BUTTON_RIGHT) && rmb_released) ||
          (mouse_drag_button == static_cast<std::uint8_t>(SDL_BUTTON_MIDDLE) && mmb_released);

      if (release_for_button) {
        mouse_drag = MouseDragMode::None;
        mouse_drag_button = 0;
        mouse_drag_started_on_scene = false;
      }
    }

    const bool allow_mouse = allow_mouse_new || (mouse_drag_started_on_scene && mouse_drag != MouseDragMode::None);

    if (!touch_gesture_active) {
      if (!fingers.empty() && allow_mouse_new) {
        touch_gesture_active = true;
      }
    } else {
      if (fingers.empty()) {
        touch_gesture_active = false;
      }
    }

    const float cp = std::cos(pitch_goal);
    const float sp = std::sin(pitch_goal);
    const float cy = std::cos(yaw_goal);
    const float sy = std::sin(yaw_goal);

    const glm::vec3 dir_from_target = glm::normalize(glm::vec3(cp * cy, sp, cp * sy));
    const glm::vec3 cam_pos_goal = target_goal + (dir_from_target * distance_goal);
    const glm::vec3 forward = glm::normalize(target_goal - cam_pos_goal);
    const glm::vec3 world_up = glm::vec3(0.0F, 1.0F, 0.0F);

    glm::vec3 right = glm::cross(forward, world_up);
    const float right_len2 = glm::dot(right, right);
    if (right_len2 > 1e-8F) {
      right = right * (1.0F / std::sqrt(right_len2));
    } else {
      right = glm::vec3(1.0F, 0.0F, 0.0F);
    }
    const glm::vec3 up = glm::normalize(glm::cross(right, forward));

    glm::vec2 orbit_delta_px(0.0F);
    glm::vec2 pan_delta_px(0.0F);

    if (allow_mouse && mouse_drag == MouseDragMode::Orbit) {
      orbit_delta_px = mouse_rel_px;
    } else if (allow_mouse && mouse_drag == MouseDragMode::Pan) {
      pan_delta_px = mouse_rel_px;
    }

    glm::vec2 touch_orbit_px(0.0F);
    glm::vec2 touch_pan_px(0.0F);
    float touch_pinch_px = 0.0F;

    if (touch_gesture_active) {
      if (fingers.size() == 1U) {
        const auto& st = fingers.begin()->second;
        touch_orbit_px = st.pos_px - st.prev_px;
      } else if (fingers.size() >= 2U) {
        auto it = fingers.begin();
        const auto& a = it->second;
        ++it;
        const auto& b = it->second;

        const glm::vec2 c_now = (a.pos_px + b.pos_px) * 0.5F;
        const glm::vec2 c_prev = (a.prev_px + b.prev_px) * 0.5F;
        touch_pan_px = c_now - c_prev;

        const float d_now = glm::length(a.pos_px - b.pos_px);
        const float d_prev = glm::length(a.prev_px - b.prev_px);
        touch_pinch_px = d_now - d_prev;
      }
    }

    glm::vec2 wheel_pan_px(0.0F);
    float wheel_zoom = 0.0F;
    if (allow_mouse_new && (wheel.x != 0.0F || wheel.y != 0.0F)) {
      if (io.KeyShift) {
        wheel_pan_px = glm::vec2(wheel.x, wheel.y) * 48.0F;
      } else {
        wheel_zoom = wheel.y;
      }
    }

    glm::vec3 key_pan_world(0.0F);
    glm::vec2 key_orbit(0.0F);
    float key_zoom = 0.0F;

    if (allow_keyboard) {
      const bool* keys = SDL_GetKeyboardState(nullptr);
      if (keys != nullptr) {
        auto key = [&](const SDL_Scancode sc) -> bool {
          return keys[static_cast<std::size_t>(sc)];
        };

        const float shift_mul = io.KeyShift ? 3.0F : 1.0F;
        const float ctrl_mul = io.KeyCtrl ? 0.25F : 1.0F;
        const float speed_mul = shift_mul * ctrl_mul;

        const float base_pan_speed = std::clamp(distance_goal * 0.65F, 0.5F, 50.0F);
        const float pan_speed = base_pan_speed * speed_mul;

        const float f = (key(SDL_SCANCODE_W) ? 1.0F : 0.0F) - (key(SDL_SCANCODE_S) ? 1.0F : 0.0F);
        const float r_ = (key(SDL_SCANCODE_D) ? 1.0F : 0.0F) - (key(SDL_SCANCODE_A) ? 1.0F : 0.0F);
        const float u_ = (key(SDL_SCANCODE_E) ? 1.0F : 0.0F) - (key(SDL_SCANCODE_Q) ? 1.0F : 0.0F);

        key_pan_world += (right * (r_ * pan_speed * dt));
        key_pan_world += (up * (u_ * pan_speed * dt));
        key_pan_world += (forward * (f * pan_speed * dt));

        const float yaw_k = (key(SDL_SCANCODE_RIGHT) ? 1.0F : 0.0F) - (key(SDL_SCANCODE_LEFT) ? 1.0F : 0.0F);
        const float pitch_k = (key(SDL_SCANCODE_UP) ? 1.0F : 0.0F) - (key(SDL_SCANCODE_DOWN) ? 1.0F : 0.0F);

        key_orbit.x += yaw_k;
        key_orbit.y += pitch_k;

        const float zoom_in = key(SDL_SCANCODE_EQUALS) ? 1.0F : 0.0F;
        const float zoom_out = key(SDL_SCANCODE_MINUS) ? 1.0F : 0.0F;
        const float zoom_in2 = key(SDL_SCANCODE_KP_PLUS) ? 1.0F : 0.0F;
        const float zoom_out2 = key(SDL_SCANCODE_KP_MINUS) ? 1.0F : 0.0F;

        key_zoom += (zoom_in + zoom_in2) - (zoom_out + zoom_out2);
      }
    }

    glm::vec3 pad_pan_world(0.0F);
    glm::vec2 pad_orbit(0.0F);
    float pad_zoom = 0.0F;

    if (allow_gamepad) {
      ensure_gamepad_opened();
      if (gamepad != nullptr) {
        const float deadzone = 0.12F;

        float lx = normalize_stick_axis(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX));
        float ly = normalize_stick_axis(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY));
        float rx = normalize_stick_axis(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTX));
        float ry = normalize_stick_axis(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTY));

        lx = cubic_response(remap_deadzone(lx, deadzone));
        ly = cubic_response(remap_deadzone(ly, deadzone));
        rx = cubic_response(remap_deadzone(rx, deadzone));
        ry = cubic_response(remap_deadzone(ry, deadzone));

        const float lt = normalize_trigger_axis(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
        const float rt = normalize_trigger_axis(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
        const float zoom_axis = rt - lt;

        const float base_pan_speed = std::clamp(distance_goal * 0.65F, 0.5F, 60.0F);
        const float pan_speed = base_pan_speed * (io.KeyShift ? 2.0F : 1.0F);

        pad_pan_world += right * (lx * pan_speed * dt);
        pad_pan_world += forward * ((-ly) * pan_speed * dt);

        pad_orbit.x += rx;
        pad_orbit.y += (-ry);

        pad_zoom += zoom_axis;
      }
    }

    bool manual_input = false;

    if (allow_mouse && (orbit_delta_px.x != 0.0F || orbit_delta_px.y != 0.0F)) {
      const float min_dim = static_cast<float>(std::max(1, std::min(fb_w, fb_h)));
      const float rot_per_px = (std::numbers::pi_v<float> / min_dim) * 1.25F;
      yaw_goal += (-orbit_delta_px.x) * rot_per_px;
      pitch_goal += (-orbit_delta_px.y) * rot_per_px;
      pitch_goal = clamp_pitch_rad(pitch_goal);
      manual_input = true;
    }

    if (touch_gesture_active && (touch_orbit_px.x != 0.0F || touch_orbit_px.y != 0.0F)) {
      const float min_dim = static_cast<float>(std::max(1, std::min(fb_w, fb_h)));
      const float rot_per_px = (std::numbers::pi_v<float> / min_dim) * 1.35F;
      yaw_goal += (-touch_orbit_px.x) * rot_per_px;
      pitch_goal += (-touch_orbit_px.y) * rot_per_px;
      pitch_goal = clamp_pitch_rad(pitch_goal);
      manual_input = true;
    }

    if (key_orbit.x != 0.0F || key_orbit.y != 0.0F) {
      const float orbit_speed = 1.25F;
      yaw_goal += key_orbit.x * orbit_speed * dt;
      pitch_goal += key_orbit.y * orbit_speed * dt;
      pitch_goal = clamp_pitch_rad(pitch_goal);
      manual_input = true;
    }

    if (pad_orbit.x != 0.0F || pad_orbit.y != 0.0F) {
      const float orbit_speed = 2.3F;
      yaw_goal += pad_orbit.x * orbit_speed * dt;
      pitch_goal += pad_orbit.y * orbit_speed * dt;
      pitch_goal = clamp_pitch_rad(pitch_goal);
      manual_input = true;
    }

    if (allow_mouse && (pan_delta_px.x != 0.0F || pan_delta_px.y != 0.0F)) {
      const float fov = glm::radians(kCameraFovYDeg);
      const float pan_scale = (2.0F * std::tan(fov * 0.5F) * distance_goal) / h;
      target_goal += (-pan_delta_px.x * pan_scale) * right;
      target_goal += (pan_delta_px.y * pan_scale) * up;
      manual_input = true;
    }

    if (touch_gesture_active && (touch_pan_px.x != 0.0F || touch_pan_px.y != 0.0F)) {
      const float fov = glm::radians(kCameraFovYDeg);
      const float pan_scale = (2.0F * std::tan(fov * 0.5F) * distance_goal) / h;
      target_goal += (-touch_pan_px.x * pan_scale) * right;
      target_goal += (touch_pan_px.y * pan_scale) * up;
      manual_input = true;
    }

    if (allow_mouse_new && (wheel_pan_px.x != 0.0F || wheel_pan_px.y != 0.0F)) {
      const float fov = glm::radians(kCameraFovYDeg);
      const float pan_scale = (2.0F * std::tan(fov * 0.5F) * distance_goal) / h;
      target_goal += (-wheel_pan_px.x * pan_scale) * right;
      target_goal += (wheel_pan_px.y * pan_scale) * up;
      manual_input = true;
    }

    if (key_pan_world != glm::vec3(0.0F)) {
      target_goal += key_pan_world;
      manual_input = true;
    }
    if (pad_pan_world != glm::vec3(0.0F)) {
      target_goal += pad_pan_world;
      manual_input = true;
    }

    float zoom_steps = 0.0F;
    if (wheel_zoom != 0.0F) {
      zoom_steps += wheel_zoom;
      manual_input = true;
    }
    if (touch_gesture_active && touch_pinch_px != 0.0F) {
      const float norm = 0.25F * static_cast<float>(std::min(fb_w, fb_h));
      const float denom = std::max(norm, 1.0F);
      zoom_steps += touch_pinch_px / denom;
      manual_input = true;
    }
    if (key_zoom != 0.0F) {
      zoom_steps += key_zoom * 90.0F * dt;
      manual_input = true;
    }
    if (pad_zoom != 0.0F) {
      zoom_steps += pad_zoom * 120.0F * dt;
      manual_input = true;
    }

    if (zoom_steps != 0.0F) {
      const float zoom_factor = std::exp(-zoom_steps * 0.18F);
      distance_goal = std::clamp(distance_goal * zoom_factor, 2.0F, 120.0F);
    }

    if (manual_input) {
      manual_idle_seconds = 0.0F;
    } else {
      manual_idle_seconds = std::min(manual_idle_seconds + dt, 10.0F);
    }

    const float resume_delay = 0.35F;
    const float auto_target = (auto_rotate_enabled && manual_idle_seconds >= resume_delay) ? 1.0F : 0.0F;

    const float auto_hl = manual_input ? 0.06F : 0.18F;
    spring_scalar(auto_weight, auto_weight_vel, auto_target, auto_hl, dt);
    auto_weight = std::clamp(auto_weight, 0.0F, 1.0F);

    if (auto_rotate_enabled) {
      const float orbit_speed = 0.35F;
      yaw_goal += orbit_speed * auto_weight * dt;
    }

    const bool actively_manipulating = manual_input || (mouse_drag != MouseDragMode::None) || touch_gesture_active;

    const float hl_orbit = actively_manipulating ? 0.025F : 0.08F;
    const float hl_pan = actively_manipulating ? 0.03F : 0.10F;
    const float hl_zoom = actively_manipulating ? 0.03F : 0.10F;

    spring_scalar(yaw, yaw_vel, yaw_goal, hl_orbit, dt);
    spring_scalar(pitch, pitch_vel, pitch_goal, hl_orbit, dt);
    pitch = clamp_pitch_rad(pitch);

    spring_scalar(distance, distance_vel, distance_goal, hl_zoom, dt);
    distance = std::clamp(distance, 2.0F, 120.0F);

    spring_vec3(target, target_vel, target_goal, hl_pan, dt);
  }

  [[nodiscard]] glm::vec3 camera_position() const {
    const float cp = std::cos(pitch);
    const float sp = std::sin(pitch);
    const float cy = std::cos(yaw);
    const float sy = std::sin(yaw);

    const glm::vec3 dir_from_target = glm::normalize(glm::vec3(cp * cy, sp, cp * sy));
    return target + (dir_from_target * distance);
  }

  [[nodiscard]] glm::vec3 camera_target() const {
    return target;
  }
};

struct VolumeCli {
  std::optional<std::filesystem::path> path;
};

[[nodiscard]] VolumeCli parse_cli(const int argc, char** argv) {
  VolumeCli out{};
  if (argc >= 2 && argv != nullptr && argv[1] != nullptr) {
    const std::string_view arg1{argv[1]};
    if (!arg1.empty()) {
      out.path = std::filesystem::path(std::string(arg1));
    }
  }
  return out;
}

}

struct App {  // NOLINT(clang-analyzer-optin.performance.Padding)
  SDL_Window* window = nullptr;
  SDL_WindowID window_id = 0;
  bool should_quit = false;

  bool fullscreen = false;
  int windowed_x = kDefaultWindowX;
  int windowed_y = kDefaultWindowY;
  int windowed_w = kDefaultWindowW;
  int windowed_h = kDefaultWindowH;

  VkInstance instance = VK_NULL_HANDLE;
  VkDebugUtilsMessengerEXT debug_messenger = VK_NULL_HANDLE;

  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  std::uint32_t queue_family = 0;
  VkQueue compute_queue = VK_NULL_HANDLE;
  std::uint32_t compute_queue_family = 0;
  bool has_async_compute = false;

  VkDescriptorPool imgui_descriptor_pool = VK_NULL_HANDLE;

  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  ImGui_ImplVulkanH_Window main_window_data;

  std::uint32_t min_image_count = kMinSwapchainImageCount;
  bool swapchain_rebuild = false;

  VkPipelineLayout triangle_pipeline_layout = VK_NULL_HANDLE;
  VkPipeline triangle_pipeline = VK_NULL_HANDLE;
  VkShaderModule triangle_ts = VK_NULL_HANDLE;
  VkShaderModule triangle_ms = VK_NULL_HANDLE;
  VkShaderModule triangle_fs = VK_NULL_HANDLE;

  std::vector<VkImageLayout> swapchain_image_layouts;

  std::array<VkFence, kMaxFramesInFlight> in_flight_fences{};
  std::vector<VkFence> images_in_flight;
  std::vector<VkSemaphore> render_complete_semaphores;
  std::uint32_t current_frame = 0;

  std::filesystem::path exe_dir;
  std::filesystem::path shader_dir;

  bool vsync_enabled = true;
  bool prev_f11_down = false;
  bool prev_esc_down = false;

  bool auto_rotate_enabled = true;
  CameraController camera;

  nanovdb::GridHandle<nanovdb::HostBuffer> nanovdb_handle;
  std::filesystem::path nanovdb_loaded_path;
  bool nanovdb_loaded_from_file = false;

  std::uint32_t nanovdb_upper_count = 0;
  std::uint32_t nanovdb_lower_count = 0;

  struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    void* mapped = nullptr;
  };

  struct AccelStructure {
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    Buffer storage{};
  };

  struct alignas(kStd140Alignment) CameraUBO {
    glm::mat4 view_proj{};
    glm::vec4 camera_pos_time{};
    glm::vec4 light_dir_pad{};
    glm::vec4 shadow_params{};
  };

  struct MemoryTypeQuery {
    std::uint32_t type_filter = 0;
    VkMemoryPropertyFlags properties = 0;
  };

  struct BufferCreateParams {
    VkDeviceSize size = 0;
    VkBufferUsageFlags usage = 0;
    VkMemoryPropertyFlags memory_properties = 0;
    bool needs_device_address = false;
  };

  VkDescriptorSetLayout scene_set_layout = VK_NULL_HANDLE;
  VkDescriptorPool scene_descriptor_pool = VK_NULL_HANDLE;
  VkDescriptorSet scene_descriptor_set = VK_NULL_HANDLE;

  Buffer camera_ubo_buffer{};

  Buffer nanovdb_gpu_buffer{};

  Buffer rt_cube_vertex_buffer{};
  Buffer rt_cube_index_buffer{};
  Buffer rt_instance_buffer{};
  Buffer rt_scratch_buffer{};
  AccelStructure blas{};
  AccelStructure tlas{};

  VkCommandPool rt_cmd_pool = VK_NULL_HANDLE;

  VkFormat depth_format = VK_FORMAT_UNDEFINED;
  VkImage depth_image = VK_NULL_HANDLE;
  VkDeviceMemory depth_image_memory = VK_NULL_HANDLE;
  VkImageView depth_image_view = VK_NULL_HANDLE;
  VkImageLayout depth_image_layout = VK_IMAGE_LAYOUT_UNDEFINED;

  VkDeviceSize as_scratch_alignment = 1;

  [[nodiscard]] VkShaderModule create_shader_module(const std::vector<std::uint32_t>& spirv) const {
    const VkShaderModuleCreateInfo ci = [&spirv]() {
      VkShaderModuleCreateInfo info{};
      info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
      info.pNext = nullptr;
      info.flags = 0;
      info.codeSize = spirv.size() * sizeof(std::uint32_t);
      info.pCode = spirv.data();
      return info;
    }();

    VkShaderModule mod = VK_NULL_HANDLE;
    check_vk_result(vkCreateShaderModule(device, &ci, nullptr, &mod));
    return mod;
  }

  [[nodiscard]] std::uint32_t find_memory_type(const MemoryTypeQuery& query) const {
    VkPhysicalDeviceMemoryProperties mem_props{};
    vkGetPhysicalDeviceMemoryProperties(physical_device, &mem_props);

    const std::span<const VkMemoryType> mem_types{
        std::data(mem_props.memoryTypes),
        mem_props.memoryTypeCount,
    };
    for (std::uint32_t i = 0; i < mem_types.size(); ++i) {
      const bool type_ok = (query.type_filter & (1U << i)) != 0U;
      const bool props_ok = (mem_types[static_cast<std::size_t>(i)].propertyFlags &
                             query.properties) == query.properties;
      if (type_ok && props_ok) {
        return i;
      }
    }

    log_error("Failed to find suitable Vulkan memory type.");
    std::abort();
  }

  [[nodiscard]] VkDeviceAddress get_buffer_device_address(VkBuffer buffer) const {
    const VkBufferDeviceAddressInfo info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
        .pNext = nullptr,
        .buffer = buffer,
    };
    return vkGetBufferDeviceAddress(device, &info);
  }

  void destroy_buffer(Buffer& b) const {
    if (b.mapped != nullptr) {
      vkUnmapMemory(device, b.memory);
      b.mapped = nullptr;
    }
    if (b.buffer != VK_NULL_HANDLE) {
      vkDestroyBuffer(device, b.buffer, nullptr);
      b.buffer = VK_NULL_HANDLE;
    }
    if (b.memory != VK_NULL_HANDLE) {
      vkFreeMemory(device, b.memory, nullptr);
      b.memory = VK_NULL_HANDLE;
    }
    b.size = 0;
  }

  void create_buffer(Buffer& out, const BufferCreateParams& params) const {
    if (out.buffer != VK_NULL_HANDLE || out.memory != VK_NULL_HANDLE) {
      destroy_buffer(out);
    }

    const VkBufferCreateInfo buf_ci{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .size = params.size,
        .usage = params.usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
    };

    check_vk_result(vkCreateBuffer(device, &buf_ci, nullptr, &out.buffer));

    VkMemoryRequirements mem_req{};
    vkGetBufferMemoryRequirements(device, out.buffer, &mem_req);

    VkMemoryAllocateFlagsInfo flags_info{};
    flags_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
    flags_info.pNext = nullptr;
    flags_info.flags = params.needs_device_address
               ? static_cast<VkMemoryAllocateFlags>(
                 VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT)
               : VkMemoryAllocateFlags{0};
    flags_info.deviceMask = 0U;

    const VkMemoryAllocateInfo alloc_info{
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = params.needs_device_address ? static_cast<const void*>(&flags_info) : nullptr,
        .allocationSize = mem_req.size,
        .memoryTypeIndex = find_memory_type(MemoryTypeQuery{mem_req.memoryTypeBits,
                                params.memory_properties}),
    };

    check_vk_result(vkAllocateMemory(device, &alloc_info, nullptr, &out.memory));
    check_vk_result(vkBindBufferMemory(device, out.buffer, out.memory, 0));

    out.size = params.size;

    if ((params.memory_properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0U) {
      void* mapped = nullptr;
      check_vk_result(vkMapMemory(device, out.memory, 0, VK_WHOLE_SIZE, 0, &mapped));
      out.mapped = mapped;
    }
  }

  [[nodiscard]] VkFormat pick_depth_format() const {
    const std::array<VkFormat, 3> candidates = {
      VK_FORMAT_D24_UNORM_S8_UINT,
      VK_FORMAT_D16_UNORM,
      VK_FORMAT_D32_SFLOAT,
    };

    for (const VkFormat fmt : candidates) {
      VkFormatProperties props{};
      vkGetPhysicalDeviceFormatProperties(physical_device, fmt, &props);
      if ((props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0U) {
        return fmt;
      }
    }

    log_error("Failed to find a supported depth format.");
    std::abort();
  }

  void destroy_depth_resources() {
    if (depth_image_view != VK_NULL_HANDLE) {
      vkDestroyImageView(device, depth_image_view, nullptr);
      depth_image_view = VK_NULL_HANDLE;
    }
    if (depth_image != VK_NULL_HANDLE) {
      vkDestroyImage(device, depth_image, nullptr);
      depth_image = VK_NULL_HANDLE;
    }
    if (depth_image_memory != VK_NULL_HANDLE) {
      vkFreeMemory(device, depth_image_memory, nullptr);
      depth_image_memory = VK_NULL_HANDLE;
    }
    depth_image_layout = VK_IMAGE_LAYOUT_UNDEFINED;
  }

  void create_or_recreate_depth_resources(const std::uint32_t width, const std::uint32_t height) {
    if (depth_format == VK_FORMAT_UNDEFINED) {
      depth_format = pick_depth_format();
    }

    destroy_depth_resources();

    const VkImageCreateInfo img_ci{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = depth_format,
        .extent = VkExtent3D{width, height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };

    check_vk_result(vkCreateImage(device, &img_ci, nullptr, &depth_image));

    VkMemoryRequirements mem_req{};
    vkGetImageMemoryRequirements(device, depth_image, &mem_req);

    const VkMemoryAllocateInfo alloc{
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = nullptr,
        .allocationSize = mem_req.size,
        .memoryTypeIndex = find_memory_type(
            MemoryTypeQuery{mem_req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT}),
    };
    check_vk_result(vkAllocateMemory(device, &alloc, nullptr, &depth_image_memory));
    check_vk_result(vkBindImageMemory(device, depth_image, depth_image_memory, 0));

    VkImageAspectFlags depth_aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    if (depth_format == VK_FORMAT_D24_UNORM_S8_UINT ||
        depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
      depth_aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
    }

    const VkImageViewCreateInfo view_ci{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .image = depth_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = depth_format,
        .components = VkComponentMapping{
            VK_COMPONENT_SWIZZLE_IDENTITY,
            VK_COMPONENT_SWIZZLE_IDENTITY,
            VK_COMPONENT_SWIZZLE_IDENTITY,
            VK_COMPONENT_SWIZZLE_IDENTITY,
        },
        .subresourceRange = VkImageSubresourceRange{
            .aspectMask = depth_aspect,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };

    check_vk_result(vkCreateImageView(device, &view_ci, nullptr, &depth_image_view));
    depth_image_layout = VK_IMAGE_LAYOUT_UNDEFINED;
  }

  [[nodiscard]] static nanovdb::GridHandle<nanovdb::HostBuffer> make_default_grid_8_spheres() {
    constexpr double voxel_size = 1.0;
    constexpr double half_width = 3.0;
    constexpr double radius = 6.0;
    constexpr double spacing = 18.0;

    std::vector<nanovdb::Vec3d> centers;
    centers.reserve(8);
    for (int z = 0; z < 2; ++z) {
      for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
          const double cx = (static_cast<double>(x) - 0.5) * spacing;
          const double cy = (static_cast<double>(y) - 0.5) * spacing;
          const double cz = (static_cast<double>(z) - 0.5) * spacing;
          centers.emplace_back(cx, cy, cz);
        }
      }
    }

    nanovdb::GridHandle<nanovdb::HostBuffer> handle =
      nanovdb::tools::createLevelSetSphere<float, nanovdb::HostBuffer>(
        radius, centers[0], voxel_size, half_width);

    return handle;
  }

  void load_volume_from_cli_or_default(const int argc, char** argv) {
    const VolumeCli cli = parse_cli(argc, argv);

    try {
      if (cli.path.has_value()) {
        nanovdb_loaded_path = *cli.path;
        nanovdb_handle = nanovdb::io::readGrid<nanovdb::HostBuffer>(nanovdb_loaded_path.string());
        nanovdb_loaded_from_file = true;
      } else {
        nanovdb_handle = make_default_grid_8_spheres();
        nanovdb_loaded_from_file = false;
        nanovdb_loaded_path.clear();
      }
    } catch (const std::exception& e) {
      log_error(std::format("Failed to load/build NanoVDB grid: {}", e.what()));
      std::abort();
    }

    const nanovdb::GridMetaData* meta = nanovdb_handle.gridMetaData();
    if (meta == nullptr) {
      log_error("NanoVDB handle has no metadata.");
      std::abort();
    }

    if (meta->gridType() != nanovdb::GridType::Float) {
      log_error(std::format("NanoVDB grid type is not float (gridType={}): expected Float.",
                            static_cast<int>(meta->gridType())));
      std::abort();
    }

    void* raw = nanovdb_handle.data();
    const std::size_t bytes = nanovdb_handle.bufferSize();
    if (raw == nullptr || bytes == 0) {
      log_error("NanoVDB handle data is null/empty.");
      std::abort();
    }
    if ((bytes % 4U) != 0U) {
      log_error("NanoVDB buffer size is not a multiple of 4 bytes (unexpected).");
      std::abort();
    }

    auto* words = static_cast<std::uint32_t*>(raw);
    const std::uint64_t word_count = bytes / 4U;
    const pnanovdb_buf_t buf = pnanovdb_make_buf(words, word_count);

    const pnanovdb_grid_handle_t grid{pnanovdb_address_null()};
    const pnanovdb_tree_handle_t tree = pnanovdb_grid_get_tree(buf, grid);
    nanovdb_upper_count = pnanovdb_tree_get_node_count_upper(buf, tree);
    nanovdb_lower_count = pnanovdb_tree_get_node_count_lower(buf, tree);

    if (nanovdb_upper_count == 0 || nanovdb_lower_count == 0) {
      log_error("NanoVDB grid contains no upper/lower internal nodes (nothing to render).");
    }
  }

  void create_scene_descriptors_and_buffers() {
    create_buffer(camera_ubo_buffer,
                  BufferCreateParams{.size = sizeof(CameraUBO),
                                     .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                     .memory_properties = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                     .needs_device_address = false});

    void* raw = nanovdb_handle.data();
    const std::size_t bytes = nanovdb_handle.bufferSize();
    if (raw == nullptr || bytes == 0) {
      log_error("NanoVDB handle is empty when creating GPU buffer.");
      std::abort();
    }

    const VkDeviceSize upload_size = align_up(static_cast<VkDeviceSize>(bytes), 4);
    create_buffer(nanovdb_gpu_buffer,
                  BufferCreateParams{.size = upload_size,
                                     .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                     .memory_properties = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                     .needs_device_address = false});

    if (nanovdb_gpu_buffer.mapped == nullptr) {
      log_error("NanoVDB GPU buffer was expected to be mapped (host visible).");
      std::abort();
    }
    std::memcpy(nanovdb_gpu_buffer.mapped, raw, bytes);
    if (upload_size > bytes) {
      std::memset(static_cast<std::byte*>(nanovdb_gpu_buffer.mapped) + bytes, 0,
          upload_size - bytes);
    }

    const VkDescriptorSetLayoutBinding b0{
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT |
                      VK_SHADER_STAGE_FRAGMENT_BIT,
        .pImmutableSamplers = nullptr,
    };
    const VkDescriptorSetLayoutBinding b1{
        .binding = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT |
                      VK_SHADER_STAGE_FRAGMENT_BIT,
        .pImmutableSamplers = nullptr,
    };
    const VkDescriptorSetLayoutBinding b2{
        .binding = 2,
        .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        .pImmutableSamplers = nullptr,
    };

    const std::array<VkDescriptorSetLayoutBinding, 3> bindings = {b0, b1, b2};

    const VkDescriptorSetLayoutCreateInfo layout_ci{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .bindingCount = static_cast<std::uint32_t>(bindings.size()),
        .pBindings = bindings.data(),
    };

    check_vk_result(vkCreateDescriptorSetLayout(device, &layout_ci, nullptr, &scene_set_layout));

    const std::array<VkDescriptorPoolSize, 3> pool_sizes = {
        VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
        VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1},
        VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1},
    };

    const VkDescriptorPoolCreateInfo pool_ci{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .maxSets = 1,
        .poolSizeCount = static_cast<std::uint32_t>(pool_sizes.size()),
        .pPoolSizes = pool_sizes.data(),
    };

    check_vk_result(vkCreateDescriptorPool(device, &pool_ci, nullptr, &scene_descriptor_pool));

    const VkDescriptorSetAllocateInfo alloc_info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .pNext = nullptr,
        .descriptorPool = scene_descriptor_pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &scene_set_layout,
    };

    check_vk_result(vkAllocateDescriptorSets(device, &alloc_info, &scene_descriptor_set));
  }

  void destroy_scene_descriptors_and_buffers() {
    if (scene_descriptor_pool != VK_NULL_HANDLE) {
      vkDestroyDescriptorPool(device, scene_descriptor_pool, nullptr);
      scene_descriptor_pool = VK_NULL_HANDLE;
    }
    scene_descriptor_set = VK_NULL_HANDLE;

    if (scene_set_layout != VK_NULL_HANDLE) {
      vkDestroyDescriptorSetLayout(device, scene_set_layout, nullptr);
      scene_set_layout = VK_NULL_HANDLE;
    }

    destroy_buffer(camera_ubo_buffer);
    destroy_buffer(nanovdb_gpu_buffer);
  }

  void destroy_ray_tracing_resources() {
    if (tlas.handle != VK_NULL_HANDLE) {
      vkDestroyAccelerationStructureKHR(device, tlas.handle, nullptr);
      tlas.handle = VK_NULL_HANDLE;
    }
    destroy_buffer(tlas.storage);

    if (blas.handle != VK_NULL_HANDLE) {
      vkDestroyAccelerationStructureKHR(device, blas.handle, nullptr);
      blas.handle = VK_NULL_HANDLE;
    }
    destroy_buffer(blas.storage);

    destroy_buffer(rt_scratch_buffer);
    destroy_buffer(rt_instance_buffer);
    destroy_buffer(rt_cube_vertex_buffer);
    destroy_buffer(rt_cube_index_buffer);

    if (rt_cmd_pool != VK_NULL_HANDLE) {
      vkDestroyCommandPool(device, rt_cmd_pool, nullptr);
      rt_cmd_pool = VK_NULL_HANDLE;
    }
  }

  void create_ray_tracing_command_pool() {
    if (rt_cmd_pool != VK_NULL_HANDLE) {
      return;
    }

    const VkCommandPoolCreateInfo pool_ci{
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = has_async_compute ? compute_queue_family : queue_family,
    };
    check_vk_result(vkCreateCommandPool(device, &pool_ci, nullptr, &rt_cmd_pool));
  }

  void build_acceleration_structures();
  void update_scene_descriptor_set();

  void init_scene_resources() {
    create_scene_descriptors_and_buffers();
    build_acceleration_structures();
    update_scene_descriptor_set();
  }

  void destroy_scene_resources() {
    destroy_ray_tracing_resources();
    destroy_scene_descriptors_and_buffers();
  }

  void destroy_triangle_pipeline() {
    if (triangle_pipeline != VK_NULL_HANDLE) {
      vkDestroyPipeline(device, triangle_pipeline, nullptr);
      triangle_pipeline = VK_NULL_HANDLE;
    }
    if (triangle_pipeline_layout != VK_NULL_HANDLE) {
      vkDestroyPipelineLayout(device, triangle_pipeline_layout, nullptr);
      triangle_pipeline_layout = VK_NULL_HANDLE;
    }
    if (triangle_ts != VK_NULL_HANDLE) {
      vkDestroyShaderModule(device, triangle_ts, nullptr);
      triangle_ts = VK_NULL_HANDLE;
    }
    if (triangle_ms != VK_NULL_HANDLE) {
      vkDestroyShaderModule(device, triangle_ms, nullptr);
      triangle_ms = VK_NULL_HANDLE;
    }
    if (triangle_fs != VK_NULL_HANDLE) {
      vkDestroyShaderModule(device, triangle_fs, nullptr);
      triangle_fs = VK_NULL_HANDLE;
    }
  }

  void create_triangle_pipeline();

  void destroy_sync_objects() {
    for (auto& fence : in_flight_fences) {
      if (fence != VK_NULL_HANDLE) {
        vkDestroyFence(device, fence, nullptr);
        fence = VK_NULL_HANDLE;
      }
    }
    for (auto& sem : render_complete_semaphores) {
      if (sem != VK_NULL_HANDLE) {
        vkDestroySemaphore(device, sem, nullptr);
        sem = VK_NULL_HANDLE;
      }
    }
    render_complete_semaphores.clear();

    images_in_flight.clear();
    swapchain_image_layouts.clear();
    current_frame = 0;
  }

  void create_or_recreate_sync_objects() {
    const VkFenceCreateInfo fence_ci{
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };

    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
      if (in_flight_fences.at(i) == VK_NULL_HANDLE) {
        check_vk_result(vkCreateFence(device, &fence_ci, nullptr, &in_flight_fences.at(i)));
      }
    }

    for (auto& sem : render_complete_semaphores) {
      if (sem != VK_NULL_HANDLE) {
        vkDestroySemaphore(device, sem, nullptr);
        sem = VK_NULL_HANDLE;
      }
    }
    const VkSemaphoreCreateInfo semaphore_ci{
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
    };
    render_complete_semaphores.assign(main_window_data.ImageCount, VK_NULL_HANDLE);
    for (std::uint32_t i = 0; i < main_window_data.ImageCount; ++i) {
      check_vk_result(vkCreateSemaphore(device, &semaphore_ci, nullptr, &render_complete_semaphores[i]));
    }

    images_in_flight.assign(main_window_data.ImageCount, VK_NULL_HANDLE);
    swapchain_image_layouts.assign(main_window_data.ImageCount, VK_IMAGE_LAYOUT_UNDEFINED);
    current_frame = 0;
  }

  void toggle_fullscreen() {
    fullscreen = !fullscreen;

    if (fullscreen) {
      (void)SDL_GetWindowPosition(window, &windowed_x, &windowed_y);
      (void)SDL_GetWindowSize(window, &windowed_w, &windowed_h);

      if (!SDL_SetWindowFullscreen(window, true)) {
        log_error(std::format("SDL_SetWindowFullscreen(true) failed: {}", SDL_GetError()));
      }
    } else {
      if (!SDL_SetWindowFullscreen(window, false)) {
        log_error(std::format("SDL_SetWindowFullscreen(false) failed: {}", SDL_GetError()));
      }
      (void)SDL_SetWindowSize(window, windowed_w, windowed_h);
      (void)SDL_SetWindowPosition(window, windowed_x, windowed_y);
    }

    swapchain_rebuild = true;
  }

  void poll_events() {
    int fb_w = 1;
    int fb_h = 1;
    (void)SDL_GetWindowSizeInPixels(window, &fb_w, &fb_h);

    SDL_Event event{};
    while (SDL_PollEvent(&event)) {
      ImGui_ImplSDL3_ProcessEvent(&event);

      camera.on_sdl_event(event, window_id, fb_w, fb_h);

      if (event.type == SDL_EVENT_QUIT) {
        should_quit = true;
      } else if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        if (event.window.windowID == window_id) {
          should_quit = true;
        }
      } else if (event.type == SDL_EVENT_WINDOW_RESIZED ||
                 event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
                 event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
        if (event.window.windowID == window_id) {
          swapchain_rebuild = true;
        }
      }
    }
  }

  void init_window() {
    SDL_SetMainReady();

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
      log_error(std::format("Failed to initialize SDL: {}", SDL_GetError()));
      std::abort();
    }

    const auto flags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;

    window = SDL_CreateWindow(std::string(kProjectName).c_str(), windowed_w, windowed_h, flags);
    if (window == nullptr) {
      log_error(std::format("Failed to create SDL window: {}", SDL_GetError()));
      std::abort();
    }

    window_id = SDL_GetWindowID(window);
    (void)SDL_SetWindowPosition(window, windowed_x, windowed_y);
  }

  void init_vulkan();
  void init_imgui();
  void recreate_swapchain_if_needed();
  void draw_frame();
  void update_camera_ubo(int width, int height);
  void render_status_ui();
  void handle_shortcuts();
  static void begin_imgui_frame();
  void main_loop();
  void cleanup();

  int run(const int argc, char** argv) {
    exe_dir = get_executable_dir();
    shader_dir = exe_dir / "shaders";

    init_window();
    init_vulkan();

    load_volume_from_cli_or_default(argc, argv);

    init_scene_resources();

    init_imgui();
    main_loop();
    cleanup();
    return EXIT_SUCCESS;
  }
};

void App::build_acceleration_structures() {  // NOLINT(readability-function-cognitive-complexity)
  const std::array<glm::vec3, 8> cube_vertices = {
    glm::vec3{-0.5F, -0.5F, -0.5F},
    glm::vec3{+0.5F, -0.5F, -0.5F},
    glm::vec3{+0.5F, +0.5F, -0.5F},
    glm::vec3{-0.5F, +0.5F, -0.5F},
    glm::vec3{-0.5F, -0.5F, +0.5F},
    glm::vec3{+0.5F, -0.5F, +0.5F},
    glm::vec3{+0.5F, +0.5F, +0.5F},
    glm::vec3{-0.5F, +0.5F, +0.5F},
  };

  const std::array<std::uint32_t, 36> cube_indices = {
      4, 5, 6, 4, 6, 7,
      0, 3, 2, 0, 2, 1,
      1, 2, 6, 1, 6, 5,
      0, 4, 7, 0, 7, 3,
      3, 7, 6, 3, 6, 2,
      0, 1, 5, 0, 5, 4,
  };

  const VkBufferUsageFlags geo_usage =
      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

  create_buffer(rt_cube_vertex_buffer,
                BufferCreateParams{.size = sizeof(cube_vertices),
                                   .usage = geo_usage,
                                   .memory_properties = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   .needs_device_address = true});
  create_buffer(rt_cube_index_buffer,
                BufferCreateParams{.size = sizeof(cube_indices),
                                   .usage = geo_usage,
                                   .memory_properties = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   .needs_device_address = true});

  if (rt_cube_vertex_buffer.mapped == nullptr || rt_cube_index_buffer.mapped == nullptr) {
    log_error("Ray tracing geometry buffers were expected to be host-visible.");
    std::abort();
  }
  std::memcpy(rt_cube_vertex_buffer.mapped, cube_vertices.data(), sizeof(cube_vertices));
  std::memcpy(rt_cube_index_buffer.mapped, cube_indices.data(), sizeof(cube_indices));

  const VkDeviceAddress vaddr = get_buffer_device_address(rt_cube_vertex_buffer.buffer);
  const VkDeviceAddress iaddr = get_buffer_device_address(rt_cube_index_buffer.buffer);
  if (vaddr == 0 || iaddr == 0) {
    log_error("vkGetBufferDeviceAddress returned 0 for geometry buffers.");
    std::abort();
  }

  VkAccelerationStructureGeometryTrianglesDataKHR tri_data{};
  tri_data.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
  tri_data.pNext = nullptr;
  tri_data.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
  tri_data.vertexData.deviceAddress = vaddr;
  tri_data.vertexStride = sizeof(glm::vec3);
  tri_data.maxVertex = static_cast<std::uint32_t>(cube_vertices.size() - 1U);

  tri_data.indexType = VK_INDEX_TYPE_UINT32;
  tri_data.indexData.deviceAddress = iaddr;
  tri_data.transformData.deviceAddress = 0;

  VkAccelerationStructureGeometryKHR blas_geom{};
  blas_geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
  blas_geom.pNext = nullptr;
  blas_geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
  blas_geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
  blas_geom.geometry.triangles = tri_data;

  VkAccelerationStructureBuildGeometryInfoKHR blas_build_info{};
  blas_build_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
  blas_build_info.pNext = nullptr;
  blas_build_info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
  blas_build_info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
  blas_build_info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
  blas_build_info.srcAccelerationStructure = VK_NULL_HANDLE;
  blas_build_info.dstAccelerationStructure = VK_NULL_HANDLE;
  blas_build_info.geometryCount = 1;
  blas_build_info.pGeometries = &blas_geom;
  blas_build_info.ppGeometries = nullptr;
  blas_build_info.scratchData.deviceAddress = 0;

  const auto blas_primitive_count = static_cast<std::uint32_t>(cube_indices.size() / 3U);

  VkAccelerationStructureBuildSizesInfoKHR blas_sizes{};
  blas_sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
  blas_sizes.pNext = nullptr;

  vkGetAccelerationStructureBuildSizesKHR(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                          &blas_build_info, &blas_primitive_count, &blas_sizes);

  const VkBufferUsageFlags as_storage_usage =
      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

  create_buffer(blas.storage,
                BufferCreateParams{.size = blas_sizes.accelerationStructureSize,
                                   .usage = as_storage_usage,
                                   .memory_properties = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   .needs_device_address = true});

  VkAccelerationStructureCreateInfoKHR blas_ci{};
  blas_ci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
  blas_ci.pNext = nullptr;
  blas_ci.createFlags = 0;
  blas_ci.buffer = blas.storage.buffer;
  blas_ci.offset = 0;
  blas_ci.size = blas_sizes.accelerationStructureSize;
  blas_ci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
  blas_ci.deviceAddress = 0;

  check_vk_result(vkCreateAccelerationStructureKHR(device, &blas_ci, nullptr, &blas.handle));

  const std::uint32_t instance_count = nanovdb_lower_count;
  const VkDeviceSize instance_buffer_size =
      sizeof(VkAccelerationStructureInstanceKHR) * static_cast<VkDeviceSize>(instance_count);

  if (instance_count == 0) {
    log_error("Warning: lower node count is 0; ray tracing TLAS will not be built.");
    return;
  }

  create_buffer(rt_instance_buffer,
                BufferCreateParams{.size = instance_buffer_size,
                                   .usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                   .memory_properties = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   .needs_device_address = true});

  if (rt_instance_buffer.mapped == nullptr) {
    log_error("Instance buffer was expected to be host-visible.");
    std::abort();
  }

  VkAccelerationStructureDeviceAddressInfoKHR blas_addr_info{};
  blas_addr_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
  blas_addr_info.pNext = nullptr;
  blas_addr_info.accelerationStructure = blas.handle;

  const VkDeviceAddress blas_device_addr =
      vkGetAccelerationStructureDeviceAddressKHR(device, &blas_addr_info);
  if (blas_device_addr == 0) {
    log_error("vkGetAccelerationStructureDeviceAddressKHR returned 0 for BLAS.");
    std::abort();
  }

  void* raw = nanovdb_handle.data();
  const std::size_t bytes = nanovdb_handle.bufferSize();
  if (raw == nullptr || bytes == 0) {
    log_error("NanoVDB handle is empty when building TLAS instances.");
    std::abort();
  }
  if ((bytes % 4U) != 0U) {
    log_error("NanoVDB buffer size is not a multiple of 4 bytes (unexpected).");
    std::abort();
  }

  auto* words = static_cast<std::uint32_t*>(raw);
  const std::uint64_t word_count = bytes / 4U;
  const pnanovdb_buf_t pbuf = pnanovdb_make_buf(words, word_count);
  const pnanovdb_grid_handle_t grid{pnanovdb_address_null()};
  const pnanovdb_grid_type_t grid_type = pnanovdb_grid_get_grid_type(pbuf, grid);
  const pnanovdb_tree_handle_t tree = pnanovdb_grid_get_tree(pbuf, grid);

  const pnanovdb_uint64_t lower_offset = pnanovdb_tree_get_node_offset_lower(pbuf, tree);
  const pnanovdb_address_t lower_base = pnanovdb_address_offset64(tree.address, lower_offset);
  const auto lower_stride =
    static_cast<pnanovdb_uint64_t>(PNANOVDB_GRID_TYPE_GET(grid_type, lower_size));

  auto* instances = static_cast<VkAccelerationStructureInstanceKHR*>(rt_instance_buffer.mapped);

  for (std::uint32_t i = 0; i < instance_count; ++i) {
      const pnanovdb_address_t lower_addr =
        pnanovdb_address_offset64_product(lower_base, lower_stride, i);
      const pnanovdb_lower_handle_t lower{lower_addr};

      const pnanovdb_coord_t bmin = pnanovdb_lower_get_bbox_min(pbuf, lower);
      const pnanovdb_coord_t bmax = pnanovdb_lower_get_bbox_max(pbuf, lower);

    const glm::vec3 mn = glm::vec3(static_cast<float>(bmin.x),
                                   static_cast<float>(bmin.y),
                                   static_cast<float>(bmin.z));
    const glm::vec3 mx = glm::vec3(static_cast<float>(bmax.x + 1),
                                   static_cast<float>(bmax.y + 1),
                                   static_cast<float>(bmax.z + 1));

    const glm::vec3 center = 0.5F * (mn + mx);
    const glm::vec3 size = (mx - mn);

    VkAccelerationStructureInstanceKHR inst{};
    inst.transform = VkTransformMatrixKHR{{
        {size.x, 0.0F,  0.0F,  center.x},
        {0.0F,  size.y, 0.0F,  center.y},
        {0.0F,  0.0F,  size.z, center.z},
    }};
    inst.instanceCustomIndex = i & kInstanceCustomIndexMask;
    inst.mask = kInstanceMaskAll;
    inst.instanceShaderBindingTableRecordOffset = 0;
    inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    inst.accelerationStructureReference = blas_device_addr;

    instances[i] = inst;
  }

  const VkDeviceAddress inst_addr = get_buffer_device_address(rt_instance_buffer.buffer);
  if (inst_addr == 0) {
    log_error("vkGetBufferDeviceAddress returned 0 for instance buffer.");
    std::abort();
  }

  VkAccelerationStructureGeometryInstancesDataKHR inst_data{};
  inst_data.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
  inst_data.pNext = nullptr;
  inst_data.arrayOfPointers = VK_FALSE;
  inst_data.data.deviceAddress = inst_addr;

  VkAccelerationStructureGeometryKHR tlas_geom{};
  tlas_geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
  tlas_geom.pNext = nullptr;
  tlas_geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
  tlas_geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
  tlas_geom.geometry.instances = inst_data;

  VkAccelerationStructureBuildGeometryInfoKHR tlas_build_info{};
  tlas_build_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
  tlas_build_info.pNext = nullptr;
  tlas_build_info.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
  tlas_build_info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
  tlas_build_info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
  tlas_build_info.srcAccelerationStructure = VK_NULL_HANDLE;
  tlas_build_info.dstAccelerationStructure = VK_NULL_HANDLE;
  tlas_build_info.geometryCount = 1;
  tlas_build_info.pGeometries = &tlas_geom;
  tlas_build_info.ppGeometries = nullptr;
  tlas_build_info.scratchData.deviceAddress = 0;

  const std::uint32_t tlas_primitive_count = instance_count;

  VkAccelerationStructureBuildSizesInfoKHR tlas_sizes{};
  tlas_sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
  tlas_sizes.pNext = nullptr;

  vkGetAccelerationStructureBuildSizesKHR(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                          &tlas_build_info, &tlas_primitive_count, &tlas_sizes);

  create_buffer(tlas.storage,
                BufferCreateParams{.size = tlas_sizes.accelerationStructureSize,
                                   .usage = as_storage_usage,
                                   .memory_properties = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   .needs_device_address = true});

  VkAccelerationStructureCreateInfoKHR tlas_ci{};
  tlas_ci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
  tlas_ci.pNext = nullptr;
  tlas_ci.createFlags = 0;
  tlas_ci.buffer = tlas.storage.buffer;
  tlas_ci.offset = 0;
  tlas_ci.size = tlas_sizes.accelerationStructureSize;
  tlas_ci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
  tlas_ci.deviceAddress = 0;

  check_vk_result(vkCreateAccelerationStructureKHR(device, &tlas_ci, nullptr, &tlas.handle));

  const VkDeviceSize blas_scratch_size = blas_sizes.buildScratchSize;
  const VkDeviceSize tlas_scratch_size = tlas_sizes.buildScratchSize;
  const VkDeviceSize tlas_scratch_offset = align_up(blas_scratch_size, as_scratch_alignment);
  const VkDeviceSize scratch_size = tlas_scratch_offset + tlas_scratch_size;

  const VkDeviceSize scratch_alloc_size = scratch_size + as_scratch_alignment;

  create_buffer(rt_scratch_buffer,
                BufferCreateParams{.size = scratch_alloc_size,
                                   .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                   .memory_properties = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   .needs_device_address = true});

  const VkDeviceAddress scratch_base = get_buffer_device_address(rt_scratch_buffer.buffer);
  if (scratch_base == 0) {
    log_error("vkGetBufferDeviceAddress returned 0 for scratch buffer.");
    std::abort();
  }

  const VkDeviceAddress scratch_aligned =
    align_up(static_cast<VkDeviceSize>(scratch_base), as_scratch_alignment);

  const VkDeviceAddress scratch_pad = scratch_aligned - scratch_base;

  if (scratch_pad + scratch_size > rt_scratch_buffer.size) {
    log_error("Scratch buffer allocation is insufficient after alignment padding.");
    std::abort();
  }

  const VkDeviceAddress blas_scratch_addr = scratch_aligned;
  const VkDeviceAddress tlas_scratch_addr = scratch_aligned + tlas_scratch_offset;

  if ((as_scratch_alignment > 0) &&
      ((static_cast<VkDeviceSize>(blas_scratch_addr) % as_scratch_alignment) != 0 ||
       (static_cast<VkDeviceSize>(tlas_scratch_addr) % as_scratch_alignment) != 0)) {
    log_error("Scratch addresses are not aligned to minAccelerationStructureScratchOffsetAlignment.");
    std::abort();
  }

  create_ray_tracing_command_pool();

  VkCommandBuffer cmd = VK_NULL_HANDLE;
  const VkCommandBufferAllocateInfo cb_alloc{
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
      .pNext = nullptr,
      .commandPool = rt_cmd_pool,
      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
      .commandBufferCount = 1,
  };
  check_vk_result(vkAllocateCommandBuffers(device, &cb_alloc, &cmd));

  const VkCommandBufferBeginInfo cb_begin{
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .pNext = nullptr,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
      .pInheritanceInfo = nullptr,
  };
  check_vk_result(vkBeginCommandBuffer(cmd, &cb_begin));

  blas_build_info.dstAccelerationStructure = blas.handle;
  blas_build_info.scratchData.deviceAddress = blas_scratch_addr;

  VkAccelerationStructureBuildRangeInfoKHR blas_range{};
  blas_range.primitiveCount = blas_primitive_count;
  blas_range.primitiveOffset = 0;
  blas_range.firstVertex = 0;
  blas_range.transformOffset = 0;

  const std::array<const VkAccelerationStructureBuildRangeInfoKHR*, 1> blas_ranges = {
      &blas_range,
  };
  vkCmdBuildAccelerationStructuresKHR(cmd, 1, &blas_build_info, blas_ranges.data());

  const VkMemoryBarrier2 blas_to_tlas{
      .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
      .pNext = nullptr,
      .srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
      .srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
      .dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
      .dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
  };
  const VkDependencyInfo dep_blas_to_tlas{
      .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
      .pNext = nullptr,
      .dependencyFlags = 0,
      .memoryBarrierCount = 1,
      .pMemoryBarriers = &blas_to_tlas,
      .bufferMemoryBarrierCount = 0,
      .pBufferMemoryBarriers = nullptr,
      .imageMemoryBarrierCount = 0,
      .pImageMemoryBarriers = nullptr,
  };
  vkCmdPipelineBarrier2(cmd, &dep_blas_to_tlas);

  tlas_build_info.dstAccelerationStructure = tlas.handle;
  tlas_build_info.scratchData.deviceAddress = tlas_scratch_addr;

  VkAccelerationStructureBuildRangeInfoKHR tlas_range{};
  tlas_range.primitiveCount = tlas_primitive_count;
  tlas_range.primitiveOffset = 0;
  tlas_range.firstVertex = 0;
  tlas_range.transformOffset = 0;

  const std::array<const VkAccelerationStructureBuildRangeInfoKHR*, 1> tlas_ranges = {
      &tlas_range,
  };
  vkCmdBuildAccelerationStructuresKHR(cmd, 1, &tlas_build_info, tlas_ranges.data());

  const VkPipelineStageFlags2 as_read_stage =
      has_async_compute ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
                        : VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
  const VkMemoryBarrier2 as_to_shader{
      .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
      .pNext = nullptr,
      .srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
      .srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
      .dstStageMask = as_read_stage,
      .dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
  };
  const VkDependencyInfo dep_as_to_shader{
      .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
      .pNext = nullptr,
      .dependencyFlags = 0,
      .memoryBarrierCount = 1,
      .pMemoryBarriers = &as_to_shader,
      .bufferMemoryBarrierCount = 0,
      .pBufferMemoryBarriers = nullptr,
      .imageMemoryBarrierCount = 0,
      .pImageMemoryBarriers = nullptr,
  };
  vkCmdPipelineBarrier2(cmd, &dep_as_to_shader);

  check_vk_result(vkEndCommandBuffer(cmd));

  VkFence fence = VK_NULL_HANDLE;
  const VkFenceCreateInfo fence_ci{
      .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
  };
  check_vk_result(vkCreateFence(device, &fence_ci, nullptr, &fence));

  const VkCommandBufferSubmitInfo cb_submit{
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
      .pNext = nullptr,
      .commandBuffer = cmd,
      .deviceMask = 0x1,
  };

  const VkSubmitInfo2 submit{
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .pNext = nullptr,
      .flags = 0,
      .waitSemaphoreInfoCount = 0,
      .pWaitSemaphoreInfos = nullptr,
      .commandBufferInfoCount = 1,
      .pCommandBufferInfos = &cb_submit,
      .signalSemaphoreInfoCount = 0,
      .pSignalSemaphoreInfos = nullptr,
  };

  check_vk_result(vkQueueSubmit2(compute_queue, 1, &submit, fence));
  check_vk_result(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));

  vkDestroyFence(device, fence, nullptr);
  vkFreeCommandBuffers(device, rt_cmd_pool, 1, &cmd);
}

void App::update_scene_descriptor_set() {
  if (scene_descriptor_set == VK_NULL_HANDLE) {
    log_error("Scene descriptor set is null (expected allocated).");
    std::abort();
  }

  const VkDescriptorBufferInfo camera_info{
      .buffer = camera_ubo_buffer.buffer,
      .offset = 0,
      .range = sizeof(CameraUBO),
  };

  const VkDescriptorBufferInfo nanovdb_info{
      .buffer = nanovdb_gpu_buffer.buffer,
      .offset = 0,
      .range = nanovdb_gpu_buffer.size,
  };

  VkWriteDescriptorSetAccelerationStructureKHR as_write{};
  as_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
  as_write.pNext = nullptr;
  as_write.accelerationStructureCount = 1;
  as_write.pAccelerationStructures = &tlas.handle;

  const VkWriteDescriptorSet w0{
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .pNext = nullptr,
      .dstSet = scene_descriptor_set,
      .dstBinding = 0,
      .dstArrayElement = 0,
      .descriptorCount = 1,
      .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
      .pImageInfo = nullptr,
      .pBufferInfo = &camera_info,
      .pTexelBufferView = nullptr,
  };

  const VkWriteDescriptorSet w1{
      .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
      .pNext = nullptr,
      .dstSet = scene_descriptor_set,
      .dstBinding = 1,
      .dstArrayElement = 0,
      .descriptorCount = 1,
      .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
      .pImageInfo = nullptr,
      .pBufferInfo = &nanovdb_info,
      .pTexelBufferView = nullptr,
  };

  VkWriteDescriptorSet w2{};
  w2.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  w2.pNext = &as_write;
  w2.dstSet = scene_descriptor_set;
  w2.dstBinding = 2;
  w2.dstArrayElement = 0;
  w2.descriptorCount = 1;
  w2.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
  w2.pImageInfo = nullptr;
  w2.pBufferInfo = nullptr;
  w2.pTexelBufferView = nullptr;

  const std::array<VkWriteDescriptorSet, 3> writes = {w0, w1, w2};
  vkUpdateDescriptorSets(device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0,
                         nullptr);
}

void App::init_vulkan() {  // NOLINT(readability-function-cognitive-complexity)
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  main_window_data = {};
  main_window_data.PresentMode = vsync_enabled ? VK_PRESENT_MODE_FIFO_KHR
                                               : VK_PRESENT_MODE_IMMEDIATE_KHR;

  check_vk_result(volkInitialize());

#ifndef NDEBUG
  bool enable_validation = true;
#else
  bool enable_validation = false;
#endif

  const char* validation_layer = "VK_LAYER_KHRONOS_validation";
  std::vector<const char*> layers;
  if (enable_validation && instance_layer_available(validation_layer)) {
    layers.push_back(validation_layer);
  } else {
    enable_validation = false;
  }

  Uint32 sdl_ext_count = 0;
  const char* const* sdl_exts = SDL_Vulkan_GetInstanceExtensions(&sdl_ext_count);
  if (sdl_exts == nullptr || sdl_ext_count == 0) {
    log_error(std::format("SDL_Vulkan_GetInstanceExtensions() returned no extensions: {}",
                          SDL_GetError()));
    std::abort();
  }

  std::vector<const char*> instance_exts;
  instance_exts.reserve(static_cast<std::size_t>(sdl_ext_count) + 2U);
  for (Uint32 i = 0; i < sdl_ext_count; ++i) {
    instance_exts.push_back(sdl_exts[i]);
  }
  if (enable_validation) {
    instance_exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
  }

  std::uint32_t loader_version = VK_API_VERSION_1_0;
  if (vkEnumerateInstanceVersion != nullptr) {
    check_vk_result(vkEnumerateInstanceVersion(&loader_version));
  }
  const std::uint32_t app_api_version = std::min(loader_version, VK_API_VERSION_1_4);

  if (app_api_version < VK_API_VERSION_1_2) {
    log_error("Vulkan 1.2+ is required for this sample.");
    std::abort();
  }

  const VkApplicationInfo app_info{
      .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
      .pNext = nullptr,
      .pApplicationName = "nvvv",
      .applicationVersion = VK_MAKE_VERSION(0, 1, 0),
      .pEngineName = "none",
      .engineVersion = VK_MAKE_VERSION(0, 0, 0),
      .apiVersion = app_api_version,
  };

  VkDebugUtilsMessengerCreateInfoEXT dbg_ci{};
  if (enable_validation) {
    populate_debug_messenger_create_info(dbg_ci);
  }

  const VkInstanceCreateInfo inst_ci{
      .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
      .pNext = enable_validation ? static_cast<const void*>(&dbg_ci) : nullptr,
      .flags = 0,
      .pApplicationInfo = &app_info,
      .enabledLayerCount = static_cast<std::uint32_t>(layers.size()),
      .ppEnabledLayerNames = layers.data(),
      .enabledExtensionCount = static_cast<std::uint32_t>(instance_exts.size()),
      .ppEnabledExtensionNames = instance_exts.data(),
  };

  check_vk_result(vkCreateInstance(&inst_ci, nullptr, &instance));
  volkLoadInstance(instance);

  vkGetPhysicalDeviceMemoryProperties =
      [](VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties* out_props) {
        if (out_props == nullptr) {
          return;
        }
        VkPhysicalDeviceMemoryProperties2 props2{};
        props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
        vkGetPhysicalDeviceMemoryProperties2(pd, &props2);
        *out_props = props2.memoryProperties;
      };

  if (enable_validation && vkCreateDebugUtilsMessengerEXT != nullptr) {
    check_vk_result(vkCreateDebugUtilsMessengerEXT(instance, &dbg_ci, nullptr, &debug_messenger));
  }

  if (!SDL_Vulkan_CreateSurface(window, instance, nullptr, &main_window_data.Surface)) {
    log_error(std::format("SDL_Vulkan_CreateSurface() failed: {}", SDL_GetError()));
    std::abort();
  }

  const auto selection = pick_physical_device(instance, main_window_data.Surface);
  if (!selection.has_value()) {
    log_error("Failed to find a suitable Vulkan physical device.");
    std::abort();
  }
  physical_device = selection->physical_device;
  queue_family = selection->queue_family;
  compute_queue_family = selection->compute_queue_family;
  has_async_compute = selection->has_async_compute;

  const float queue_priority = kQueuePriority;
  std::vector<VkDeviceQueueCreateInfo> queue_infos;
  queue_infos.reserve(has_async_compute ? 2U : 1U);

  const VkDeviceQueueCreateInfo graphics_q_ci{
      .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .queueFamilyIndex = queue_family,
      .queueCount = 1,
      .pQueuePriorities = &queue_priority,
  };
  queue_infos.push_back(graphics_q_ci);

  if (has_async_compute) {
    const VkDeviceQueueCreateInfo compute_q_ci{
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .queueFamilyIndex = compute_queue_family,
        .queueCount = 1,
        .pQueuePriorities = &queue_priority,
    };
    queue_infos.push_back(compute_q_ci);
  }

  const bool memory_priority_ext =
      device_extension_available(physical_device, VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME);

  const bool pageable_mem_ext = device_extension_available(
      physical_device, VK_EXT_PAGEABLE_DEVICE_LOCAL_MEMORY_EXTENSION_NAME);

  VkPhysicalDeviceMemoryPriorityFeaturesEXT memory_priority_query{};
  memory_priority_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PRIORITY_FEATURES_EXT;
  memory_priority_query.pNext = nullptr;

  VkPhysicalDevicePageableDeviceLocalMemoryFeaturesEXT pageable_mem_query{};
  pageable_mem_query.sType =
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PAGEABLE_DEVICE_LOCAL_MEMORY_FEATURES_EXT;
  pageable_mem_query.pNext = nullptr;

  VkPhysicalDeviceShaderDrawParametersFeatures shader_draw_query{};
  shader_draw_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES;
  shader_draw_query.pNext = nullptr;

  VkPhysicalDeviceMeshShaderFeaturesEXT mesh_shader_query{};
  mesh_shader_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
  mesh_shader_query.pNext = nullptr;

  VkPhysicalDeviceRayQueryFeaturesKHR ray_query_query{};
  ray_query_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
  ray_query_query.pNext = nullptr;

  VkPhysicalDeviceAccelerationStructureFeaturesKHR accel_query{};
  accel_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
  accel_query.pNext = nullptr;

  VkPhysicalDeviceVulkan12Features features12_query{};
  features12_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  features12_query.pNext = nullptr;

  mesh_shader_query.pNext = shader_draw_query.pNext;
  shader_draw_query.pNext = &mesh_shader_query;

  if (pageable_mem_ext) {
    pageable_mem_query.pNext = shader_draw_query.pNext;
    shader_draw_query.pNext = &pageable_mem_query;
  }
  if (memory_priority_ext) {
    memory_priority_query.pNext = shader_draw_query.pNext;
    shader_draw_query.pNext = &memory_priority_query;
  }

  ray_query_query.pNext = &shader_draw_query;
  accel_query.pNext = &ray_query_query;
  features12_query.pNext = &accel_query;

  VkPhysicalDeviceVulkan13Features features13_query{};
  features13_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
  features13_query.pNext = &features12_query;

  VkPhysicalDeviceFeatures2 features2_query{};
  features2_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  features2_query.pNext = &features13_query;

  vkGetPhysicalDeviceFeatures2(physical_device, &features2_query);

  const bool dynamic_rendering_supported = (features13_query.dynamicRendering == VK_TRUE);
  const bool sync2_supported = (features13_query.synchronization2 == VK_TRUE);

  const bool shader_draw_supported = (shader_draw_query.shaderDrawParameters == VK_TRUE);

  const bool pageable_feature_supported =
      pageable_mem_ext && (pageable_mem_query.pageableDeviceLocalMemory == VK_TRUE);

  const bool memory_priority_feature_supported =
      memory_priority_ext && (memory_priority_query.memoryPriority == VK_TRUE);

  const bool mesh_shader_supported = (mesh_shader_query.meshShader == VK_TRUE);
  const bool task_shader_supported = (mesh_shader_query.taskShader == VK_TRUE);

  const bool ray_query_supported = (ray_query_query.rayQuery == VK_TRUE);
  const bool accel_supported = (accel_query.accelerationStructure == VK_TRUE);

  const bool buffer_device_address_supported = (features12_query.bufferDeviceAddress == VK_TRUE);
  const bool shader_int64_supported = (features2_query.features.shaderInt64 == VK_TRUE);

  if (!dynamic_rendering_supported) {
    log_error("Selected device does not support dynamicRendering (VkPhysicalDeviceVulkan13Features).");
    std::abort();
  }
  if (!sync2_supported) {
    log_error("Selected device does not support synchronization2 (VkPhysicalDeviceVulkan13Features).");
    std::abort();
  }
  if (!mesh_shader_supported || !task_shader_supported) {
    log_error("Selected device does not support required meshShader/taskShader features (VK_EXT_mesh_shader).");
    std::abort();
  }
  if (!accel_supported) {
    log_error("Selected device does not support accelerationStructure feature (VK_KHR_acceleration_structure).");
    std::abort();
  }
  if (!ray_query_supported) {
    log_error("Selected device does not support rayQuery feature (VK_KHR_ray_query).");
    std::abort();
  }
  if (!buffer_device_address_supported) {
    log_error("Selected device does not support bufferDeviceAddress (Vulkan 1.2).");
    std::abort();
  }
  if (!shader_int64_supported) {
    log_error("Selected device does not support shaderInt64 (required by PNanoVDB shaders).");
    std::abort();
  }

  VkPhysicalDeviceMeshShaderPropertiesEXT mesh_props{};
  mesh_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT;
  mesh_props.pNext = nullptr;

  VkPhysicalDeviceAccelerationStructurePropertiesKHR as_props{};
  as_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
  as_props.pNext = nullptr;

  mesh_props.pNext = &as_props;

  VkPhysicalDeviceProperties2 props2{};
  props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
  props2.pNext = &mesh_props;

  vkGetPhysicalDeviceProperties2(physical_device, &props2);
  as_scratch_alignment = std::max<VkDeviceSize>(
      as_props.minAccelerationStructureScratchOffsetAlignment, 1);

  const std::uint32_t needed_verts = 24U * kCubesPerTask;
  const std::uint32_t needed_prims = 12U * kCubesPerTask;
  if (mesh_props.maxMeshOutputVertices < needed_verts ||
      mesh_props.maxMeshOutputPrimitives < needed_prims) {
    log_error(std::format(
        "Mesh shader limits too small: need at least {} vertices and {} primitives per workgroup, "
        "but device reports {} vertices and {} primitives.",
        needed_verts, needed_prims, mesh_props.maxMeshOutputVertices,
        mesh_props.maxMeshOutputPrimitives));
    std::abort();
  }

  if (static_cast<VkDeviceSize>(mesh_props.maxTaskPayloadSize) < kTaskPayloadBytes) {
    log_error(std::format(
        "Task payload too large for this device: need {} bytes, device maxTaskPayloadSize is {}.",
        static_cast<unsigned long long>(kTaskPayloadBytes),
        static_cast<unsigned long long>(mesh_props.maxTaskPayloadSize)));
    std::abort();
  }
  if (static_cast<VkDeviceSize>(mesh_props.maxTaskPayloadAndSharedMemorySize) < kTaskPayloadAndSharedBytes) {
    log_error(std::format(
        "Task payload+shared too large for this device: need {} bytes, device maxTaskPayloadAndSharedMemorySize is {}.",
        static_cast<unsigned long long>(kTaskPayloadAndSharedBytes),
        static_cast<unsigned long long>(mesh_props.maxTaskPayloadAndSharedMemorySize)));
    std::abort();
  }

  std::vector<const char*> dev_exts = {
      VK_KHR_SWAPCHAIN_EXTENSION_NAME,
      VK_EXT_MESH_SHADER_EXTENSION_NAME,
      VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
      VK_KHR_RAY_QUERY_EXTENSION_NAME,
      VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
  };
  if (pageable_feature_supported) {
    dev_exts.push_back(VK_EXT_PAGEABLE_DEVICE_LOCAL_MEMORY_EXTENSION_NAME);
  }
  if (memory_priority_feature_supported) {
    dev_exts.push_back(VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME);
  }

  VkPhysicalDeviceMemoryPriorityFeaturesEXT memory_priority_features{};
  memory_priority_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PRIORITY_FEATURES_EXT;
  memory_priority_features.pNext = nullptr;
  memory_priority_features.memoryPriority = memory_priority_feature_supported ? VK_TRUE : VK_FALSE;

  VkPhysicalDevicePageableDeviceLocalMemoryFeaturesEXT pageable_mem_features{};
  pageable_mem_features.sType =
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PAGEABLE_DEVICE_LOCAL_MEMORY_FEATURES_EXT;
  pageable_mem_features.pNext = nullptr;
  pageable_mem_features.pageableDeviceLocalMemory =
      pageable_feature_supported ? VK_TRUE : VK_FALSE;

  VkPhysicalDeviceShaderDrawParametersFeatures shader_draw_features{};
  shader_draw_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES;
  shader_draw_features.pNext = nullptr;
  shader_draw_features.shaderDrawParameters = shader_draw_supported ? VK_TRUE : VK_FALSE;

  VkPhysicalDeviceMeshShaderFeaturesEXT mesh_shader_features{};
  mesh_shader_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
  mesh_shader_features.pNext = nullptr;
  mesh_shader_features.taskShader = VK_TRUE;
  mesh_shader_features.meshShader = VK_TRUE;

  VkPhysicalDeviceRayQueryFeaturesKHR ray_query_features{};
  ray_query_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
  ray_query_features.pNext = nullptr;
  ray_query_features.rayQuery = VK_TRUE;

  VkPhysicalDeviceAccelerationStructureFeaturesKHR accel_features{};
  accel_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
  accel_features.pNext = nullptr;
  accel_features.accelerationStructure = VK_TRUE;

  VkPhysicalDeviceVulkan12Features features12{};
  features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  features12.pNext = nullptr;
  features12.bufferDeviceAddress = VK_TRUE;
  features12.descriptorIndexing =
      (features12_query.descriptorIndexing != 0U) ? VK_TRUE : VK_FALSE;

  if (pageable_feature_supported) {
    pageable_mem_features.pNext = shader_draw_features.pNext;
    shader_draw_features.pNext = &pageable_mem_features;
  }
  if (memory_priority_feature_supported) {
    memory_priority_features.pNext = shader_draw_features.pNext;
    shader_draw_features.pNext = &memory_priority_features;
  }

  mesh_shader_features.pNext = shader_draw_features.pNext;
  shader_draw_features.pNext = &mesh_shader_features;

  ray_query_features.pNext = &shader_draw_features;
  accel_features.pNext = &ray_query_features;
  features12.pNext = &accel_features;

  VkPhysicalDeviceVulkan13Features features13{};
  features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
  features13.pNext = &features12;
  features13.synchronization2 = VK_TRUE;
  features13.dynamicRendering = VK_TRUE;

  VkPhysicalDeviceFeatures2 features2{};
  features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  features2.pNext = &features13;
  features2.features.shaderInt64 = VK_TRUE;

  const VkDeviceCreateInfo dev_ci{
      .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
      .pNext = &features2,
      .flags = 0,
      .queueCreateInfoCount = static_cast<std::uint32_t>(queue_infos.size()),
      .pQueueCreateInfos = queue_infos.data(),
      .enabledLayerCount = 0,
      .ppEnabledLayerNames = nullptr,
      .enabledExtensionCount = static_cast<std::uint32_t>(dev_exts.size()),
      .ppEnabledExtensionNames = dev_exts.data(),
      .pEnabledFeatures = nullptr,
  };

  check_vk_result(vkCreateDevice(physical_device, &dev_ci, nullptr, &device));
  volkLoadDevice(device);

  if (vkCmdDrawMeshTasksEXT == nullptr) {
    log_error("vkCmdDrawMeshTasksEXT is not available after volkLoadDevice().");
    std::abort();
  }

  if (vkCreateAccelerationStructureKHR == nullptr || vkDestroyAccelerationStructureKHR == nullptr ||
      vkGetAccelerationStructureBuildSizesKHR == nullptr || vkCmdBuildAccelerationStructuresKHR == nullptr ||
      vkGetAccelerationStructureDeviceAddressKHR == nullptr) {
    log_error("Required VK_KHR_acceleration_structure function pointers are not available.");
    std::abort();
  }
  if (vkGetBufferDeviceAddress == nullptr) {
    log_error("vkGetBufferDeviceAddress is not available after volkLoadDevice().");
    std::abort();
  }

  vkGetDeviceQueue(device, queue_family, 0, &queue);
  if (has_async_compute) {
    vkGetDeviceQueue(device, compute_queue_family, 0, &compute_queue);
  } else {
    compute_queue = queue;
  }

  const std::array<VkFormat, 4> request_formats = {VK_FORMAT_B8G8R8A8_UNORM,
                                                   VK_FORMAT_R8G8B8A8_UNORM,
                                                   VK_FORMAT_B8G8R8A8_SRGB,
                                                   VK_FORMAT_R8G8B8A8_SRGB};

  main_window_data.SurfaceFormat = ImGui_ImplVulkanH_SelectSurfaceFormat(
      physical_device, main_window_data.Surface, request_formats.data(),
      static_cast<int>(request_formats.size()), VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);

  main_window_data.UseDynamicRendering = true;

  if (vsync_enabled) {
    const std::array<VkPresentModeKHR, 1> vsync_modes = {VK_PRESENT_MODE_FIFO_KHR};
    main_window_data.PresentMode = ImGui_ImplVulkanH_SelectPresentMode(
        physical_device, main_window_data.Surface, vsync_modes.data(),
        static_cast<int>(vsync_modes.size()));
  } else {
    const std::array<VkPresentModeKHR, 3> vsync_modes = {
        VK_PRESENT_MODE_IMMEDIATE_KHR,
        VK_PRESENT_MODE_MAILBOX_KHR,
        VK_PRESENT_MODE_FIFO_KHR,
    };
    main_window_data.PresentMode = ImGui_ImplVulkanH_SelectPresentMode(
        physical_device, main_window_data.Surface, vsync_modes.data(),
        static_cast<int>(vsync_modes.size()));
  }

  int fb_w = 0;
  int fb_h = 0;
  if (!SDL_GetWindowSizeInPixels(window, &fb_w, &fb_h) || fb_w <= 0 || fb_h <= 0) {
    fb_w = windowed_w;
    fb_h = windowed_h;
  }

  ImGui_ImplVulkanH_CreateOrResizeWindow(instance, physical_device, device, &main_window_data,
                                         queue_family, nullptr, fb_w, fb_h, min_image_count, 0);

  create_or_recreate_depth_resources(static_cast<std::uint32_t>(fb_w),
                                     static_cast<std::uint32_t>(fb_h));

  create_or_recreate_sync_objects();
}

void App::init_imgui() {
  const std::array<VkDescriptorPoolSize, 11> pool_sizes = {
      VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_SAMPLER, kMaxDescriptorPerType},
      VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxDescriptorPerType},
      VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kMaxDescriptorPerType},
      VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kMaxDescriptorPerType},
      VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, kMaxDescriptorPerType},
      VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, kMaxDescriptorPerType},
      VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kMaxDescriptorPerType},
      VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kMaxDescriptorPerType},
      VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kMaxDescriptorPerType},
      VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, kMaxDescriptorPerType},
      VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, kMaxDescriptorPerType},
  };

  VkDescriptorPoolCreateInfo pool_ci{};
  pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_ci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
  pool_ci.maxSets = static_cast<std::uint32_t>(kMaxDescriptorPerType) *
                    static_cast<std::uint32_t>(pool_sizes.size());
  pool_ci.poolSizeCount = static_cast<std::uint32_t>(pool_sizes.size());
  pool_ci.pPoolSizes = pool_sizes.data();

  check_vk_result(vkCreateDescriptorPool(device, &pool_ci, nullptr, &imgui_descriptor_pool));

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();

  ImGuiIO& io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;

  ImGui::StyleColorsDark();

  if (!ImGui_ImplSDL3_InitForVulkan(window)) {
    log_error("ImGui_ImplSDL3_InitForVulkan() failed.");
    std::abort();
  }

  ImGui_ImplVulkan_InitInfo init_info{};
  init_info.ApiVersion = VK_API_VERSION_1_4;
  init_info.Instance = instance;
  init_info.PhysicalDevice = physical_device;
  init_info.Device = device;
  init_info.QueueFamily = queue_family;
  init_info.Queue = queue;
  init_info.PipelineCache = VK_NULL_HANDLE;
  init_info.DescriptorPool = imgui_descriptor_pool;
  init_info.PipelineInfoMain.RenderPass = VK_NULL_HANDLE;
  init_info.PipelineInfoMain.Subpass = 0;
  init_info.UseDynamicRendering = true;
#ifdef IMGUI_IMPL_VULKAN_HAS_DYNAMIC_RENDERING
  const VkFormat imgui_color_format = main_window_data.SurfaceFormat.format;
  VkPipelineRenderingCreateInfoKHR imgui_rendering_ci{};
  imgui_rendering_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
  imgui_rendering_ci.colorAttachmentCount = 1;
  imgui_rendering_ci.pColorAttachmentFormats = &imgui_color_format;
  imgui_rendering_ci.depthAttachmentFormat = VK_FORMAT_UNDEFINED;
  imgui_rendering_ci.stencilAttachmentFormat = VK_FORMAT_UNDEFINED;
  init_info.PipelineInfoMain.PipelineRenderingCreateInfo = imgui_rendering_ci;
#endif
  init_info.MinImageCount = min_image_count;
  init_info.ImageCount = main_window_data.ImageCount;
  init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
  init_info.Allocator = nullptr;
  init_info.CheckVkResultFn = check_vk_result;

  if (!ImGui_ImplVulkan_Init(&init_info)) {
    log_error("ImGui_ImplVulkan_Init() failed.");
    std::abort();
  }
}

void App::recreate_swapchain_if_needed() {
  if (!swapchain_rebuild) {
    return;
  }

  int fb_w = 0;
  int fb_h = 0;
  (void)SDL_GetWindowSizeInPixels(window, &fb_w, &fb_h);

  if (fb_w <= 0 || fb_h <= 0) {
    return;
  }

  swapchain_rebuild = false;

  check_vk_result(vkDeviceWaitIdle(device));

  if (vsync_enabled) {
    const std::array<VkPresentModeKHR, 1> vsync_modes = {VK_PRESENT_MODE_FIFO_KHR};
    main_window_data.PresentMode = ImGui_ImplVulkanH_SelectPresentMode(
        physical_device, main_window_data.Surface, vsync_modes.data(),
        static_cast<int>(vsync_modes.size()));
  } else {
    const std::array<VkPresentModeKHR, 3> vsync_modes = {
        VK_PRESENT_MODE_IMMEDIATE_KHR,
        VK_PRESENT_MODE_MAILBOX_KHR,
        VK_PRESENT_MODE_FIFO_KHR,
    };
    main_window_data.PresentMode = ImGui_ImplVulkanH_SelectPresentMode(
        physical_device, main_window_data.Surface, vsync_modes.data(),
        static_cast<int>(vsync_modes.size()));
  }

  ImGui_ImplVulkan_SetMinImageCount(min_image_count);
  ImGui_ImplVulkanH_CreateOrResizeWindow(instance, physical_device, device, &main_window_data,
                                         queue_family, nullptr, fb_w, fb_h, min_image_count, 0);

  create_or_recreate_depth_resources(static_cast<std::uint32_t>(fb_w),
                                     static_cast<std::uint32_t>(fb_h));

  create_or_recreate_sync_objects();
  create_triangle_pipeline();
}

void App::update_camera_ubo(const int width, const int height) {
  if (camera_ubo_buffer.mapped == nullptr) {
    return;
  }

  const ImGuiIO& io = ImGui::GetIO();
  camera.update(io.DeltaTime, width, height, io, auto_rotate_enabled);

  const std::uint64_t ticks = SDL_GetTicks();
  const float time_s = static_cast<float>(ticks) / 1000.0F;

  const float aspect = (height > 0) ? (static_cast<float>(width) / static_cast<float>(height)) : 1.0F;

  const glm::vec3 target = camera.camera_target();
  const glm::vec3 cam_pos = camera.camera_position();

  const glm::mat4 view = glm::lookAt(cam_pos, target, glm::vec3(0.0F, 1.0F, 0.0F));

  glm::mat4 proj = glm::perspective(glm::radians(kCameraFovYDeg), aspect, kCameraNear, kCameraFar);
  proj[1][1] *= -1.0F;

  const glm::mat4 view_proj = proj * view;

  const glm::vec3 light_dir = glm::normalize(glm::vec3(0.6F, 1.0F, 0.3F));

  CameraUBO ubo{};
  ubo.view_proj = view_proj;
  ubo.camera_pos_time = glm::vec4(cam_pos, time_s);
  ubo.light_dir_pad = glm::vec4(light_dir, 0.0F);
  ubo.shadow_params = glm::vec4(kShadowRayTMin, kShadowRayTMax, 0.0F, 0.0F);

  std::memcpy(camera_ubo_buffer.mapped, &ubo, sizeof(ubo));
}

void App::create_triangle_pipeline() {  // NOLINT(readability-function-cognitive-complexity)
  if (triangle_ts == VK_NULL_HANDLE) {
    const auto ts_spv = read_spirv_file(shader_dir / "main.task.spv");
    triangle_ts = create_shader_module(ts_spv);
  }
  if (triangle_ms == VK_NULL_HANDLE) {
    const auto ms_spv = read_spirv_file(shader_dir / "main.mesh.spv");
    triangle_ms = create_shader_module(ms_spv);
  }
  if (triangle_fs == VK_NULL_HANDLE) {
    const auto fs_spv = read_spirv_file(shader_dir / "main.frag.spv");
    triangle_fs = create_shader_module(fs_spv);
  }

  if (scene_set_layout == VK_NULL_HANDLE) {
    log_error("Scene descriptor set layout is null (init_scene_resources() must run first).");
    std::abort();
  }

  if (triangle_pipeline_layout == VK_NULL_HANDLE) {
    const VkPipelineLayoutCreateInfo pl_ci = [this] {
      VkPipelineLayoutCreateInfo info{};
      info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
      info.pNext = nullptr;
      info.flags = 0;
      info.setLayoutCount = 1;
      info.pSetLayouts = &scene_set_layout;
      info.pushConstantRangeCount = 0;
      info.pPushConstantRanges = nullptr;
      return info;
    }();
    check_vk_result(vkCreatePipelineLayout(device, &pl_ci, nullptr, &triangle_pipeline_layout));
  }

  if (triangle_pipeline != VK_NULL_HANDLE) {
    vkDestroyPipeline(device, triangle_pipeline, nullptr);
    triangle_pipeline = VK_NULL_HANDLE;
  }

  const std::array<VkPipelineShaderStageCreateInfo, 3> stages = {
      VkPipelineShaderStageCreateInfo{
          .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .pNext = nullptr,
          .flags = 0,
          .stage = VK_SHADER_STAGE_TASK_BIT_EXT,
          .module = triangle_ts,
          .pName = "main",
          .pSpecializationInfo = nullptr,
      },
      VkPipelineShaderStageCreateInfo{
          .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .pNext = nullptr,
          .flags = 0,
          .stage = VK_SHADER_STAGE_MESH_BIT_EXT,
          .module = triangle_ms,
          .pName = "main",
          .pSpecializationInfo = nullptr,
      },
      VkPipelineShaderStageCreateInfo{
          .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .pNext = nullptr,
          .flags = 0,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
          .module = triangle_fs,
          .pName = "main",
          .pSpecializationInfo = nullptr,
      },
  };

  const VkPipelineVertexInputStateCreateInfo vi = [] {
    VkPipelineVertexInputStateCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    info.pNext = nullptr;
    info.flags = 0;
    info.vertexBindingDescriptionCount = 0;
    info.pVertexBindingDescriptions = nullptr;
    info.vertexAttributeDescriptionCount = 0;
    info.pVertexAttributeDescriptions = nullptr;
    return info;
  }();

  const VkPipelineInputAssemblyStateCreateInfo ia = [] {
    VkPipelineInputAssemblyStateCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    info.pNext = nullptr;
    info.flags = 0;
    info.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.primitiveRestartEnable = VK_FALSE;
    return info;
  }();

  const VkViewport viewport{
      .x = 0.0F,
      .y = 0.0F,
      .width = 1.0F,
      .height = 1.0F,
      .minDepth = 0.0F,
      .maxDepth = 1.0F,
  };

  const VkRect2D scissor{
      .offset = VkOffset2D{0, 0},
      .extent = VkExtent2D{1, 1},
  };

  const VkPipelineViewportStateCreateInfo vp{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .viewportCount = 1,
      .pViewports = &viewport,
      .scissorCount = 1,
      .pScissors = &scissor,
  };

  const VkPipelineRasterizationStateCreateInfo rs{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .depthClampEnable = VK_FALSE,
      .rasterizerDiscardEnable = VK_FALSE,
      .polygonMode = VK_POLYGON_MODE_FILL,
      .cullMode = VK_CULL_MODE_FRONT_BIT,
      .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
      .depthBiasEnable = VK_FALSE,
      .depthBiasConstantFactor = 0.0F,
      .depthBiasClamp = 0.0F,
      .depthBiasSlopeFactor = 0.0F,
      .lineWidth = 1.0F,
  };

  const VkPipelineMultisampleStateCreateInfo ms{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
      .sampleShadingEnable = VK_FALSE,
      .minSampleShading = 0.0F,
      .pSampleMask = nullptr,
      .alphaToCoverageEnable = VK_FALSE,
      .alphaToOneEnable = VK_FALSE,
  };

  const VkPipelineDepthStencilStateCreateInfo ds{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .depthTestEnable = VK_TRUE,
      .depthWriteEnable = VK_TRUE,
      .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
      .depthBoundsTestEnable = VK_FALSE,
      .stencilTestEnable = VK_FALSE,
      .front = VkStencilOpState{},
      .back = VkStencilOpState{},
      .minDepthBounds = 0.0F,
      .maxDepthBounds = 1.0F,
  };

  const VkPipelineColorBlendAttachmentState cb_att{
      .blendEnable = VK_FALSE,
      .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
      .dstColorBlendFactor = VK_BLEND_FACTOR_ZERO,
      .colorBlendOp = VK_BLEND_OP_ADD,
      .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
      .dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
      .alphaBlendOp = VK_BLEND_OP_ADD,
      .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
  };

  const VkPipelineColorBlendStateCreateInfo cb{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .logicOpEnable = VK_FALSE,
      .logicOp = VK_LOGIC_OP_COPY,
      .attachmentCount = 1,
      .pAttachments = &cb_att,
      .blendConstants = {0.0F, 0.0F, 0.0F, 0.0F},
  };

  const std::array<VkDynamicState, 2> dyn_states = {VK_DYNAMIC_STATE_VIEWPORT,
                                                    VK_DYNAMIC_STATE_SCISSOR};
  const VkPipelineDynamicStateCreateInfo dyn{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .dynamicStateCount = static_cast<std::uint32_t>(dyn_states.size()),
      .pDynamicStates = dyn_states.data(),
  };

  const VkFormat color_format = main_window_data.SurfaceFormat.format;

  if (depth_format == VK_FORMAT_UNDEFINED) {
    depth_format = pick_depth_format();
  }

  const VkFormat stencil_format =
      (depth_format == VK_FORMAT_D24_UNORM_S8_UINT ||
       depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT)
          ? depth_format
          : VK_FORMAT_UNDEFINED;

  const VkPipelineRenderingCreateInfo rendering_info{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
      .pNext = nullptr,
      .viewMask = 0,
      .colorAttachmentCount = 1,
      .pColorAttachmentFormats = &color_format,
      .depthAttachmentFormat = depth_format,
      .stencilAttachmentFormat = stencil_format,
  };

  const VkGraphicsPipelineCreateInfo gp_ci{
      .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
      .pNext = &rendering_info,
      .flags = 0,
      .stageCount = static_cast<std::uint32_t>(stages.size()),
      .pStages = stages.data(),
      .pVertexInputState = &vi,
      .pInputAssemblyState = &ia,
      .pTessellationState = nullptr,
      .pViewportState = &vp,
      .pRasterizationState = &rs,
      .pMultisampleState = &ms,
      .pDepthStencilState = &ds,
      .pColorBlendState = &cb,
      .pDynamicState = &dyn,
      .layout = triangle_pipeline_layout,
      .renderPass = VK_NULL_HANDLE,
      .subpass = 0,
      .basePipelineHandle = VK_NULL_HANDLE,
      .basePipelineIndex = -1,
  };

  check_vk_result(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gp_ci, nullptr,
                                            &triangle_pipeline));
}

void App::draw_frame() {  // NOLINT(readability-function-cognitive-complexity)
  ImGui_ImplVulkanH_Window* wd = &main_window_data;

  if (wd->Swapchain == VK_NULL_HANDLE || wd->ImageCount == 0) {
    return;
  }

  if (swapchain_image_layouts.size() != static_cast<std::size_t>(wd->ImageCount) ||
      images_in_flight.size() != static_cast<std::size_t>(wd->ImageCount) ||
      render_complete_semaphores.size() != static_cast<std::size_t>(wd->ImageCount)) {
    check_vk_result(vkDeviceWaitIdle(device));
    create_or_recreate_sync_objects();
  }

  VkFence frame_fence = in_flight_fences.at(current_frame);
  check_vk_result(vkWaitForFences(device, 1, &frame_fence, VK_TRUE, UINT64_MAX));
  check_vk_result(vkResetFences(device, 1, &frame_fence));

  std::uint32_t image_index = 0;
  ImGui_ImplVulkanH_FrameSemaphores* frame_semaphores =
      &wd->FrameSemaphores[static_cast<int>(wd->SemaphoreIndex)];
  VkResult err = vkAcquireNextImageKHR(device, wd->Swapchain, UINT64_MAX,
                                       frame_semaphores->ImageAcquiredSemaphore,
                                       VK_NULL_HANDLE, &image_index);

  if (err == VK_ERROR_OUT_OF_DATE_KHR) {
    swapchain_rebuild = true;
    return;
  }
  if (err != VK_SUCCESS && err != VK_SUBOPTIMAL_KHR) {
    check_vk_result(err);
  }

  if (images_in_flight[image_index] != VK_NULL_HANDLE &&
      images_in_flight[image_index] != frame_fence) {
    check_vk_result(vkWaitForFences(device, 1, &images_in_flight[image_index], VK_TRUE, UINT64_MAX));
  }
  images_in_flight[image_index] = frame_fence;

  ImGui_ImplVulkanH_Frame* frame = &wd->Frames[static_cast<int>(image_index)];

  update_camera_ubo(wd->Width, wd->Height);

  check_vk_result(vkResetCommandPool(device, frame->CommandPool, 0));

  const VkCommandBufferBeginInfo cb_bi{
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
      .pNext = nullptr,
      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
      .pInheritanceInfo = nullptr,
  };
  check_vk_result(vkBeginCommandBuffer(frame->CommandBuffer, &cb_bi));

  const VkImageLayout previous_layout = swapchain_image_layouts[image_index];

  const VkImageMemoryBarrier2 barrier_to_color{
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
      .pNext = nullptr,
      .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
      .srcAccessMask = VK_ACCESS_2_NONE,
      .dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
      .dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
      .oldLayout = previous_layout,
      .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .image = frame->Backbuffer,
      .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                           .baseMipLevel = 0,
                           .levelCount = 1,
                           .baseArrayLayer = 0,
                           .layerCount = 1},
  };

  const VkDependencyInfo dep_to_color{
      .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
      .pNext = nullptr,
      .dependencyFlags = 0,
      .memoryBarrierCount = 0,
      .pMemoryBarriers = nullptr,
      .bufferMemoryBarrierCount = 0,
      .pBufferMemoryBarriers = nullptr,
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &barrier_to_color,
  };
  vkCmdPipelineBarrier2(frame->CommandBuffer, &dep_to_color);

  if (depth_image != VK_NULL_HANDLE && depth_image_view != VK_NULL_HANDLE &&
      depth_image_layout != VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL &&
      depth_image_layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
    VkImageAspectFlags depth_aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    VkImageLayout depth_layout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    if (depth_format == VK_FORMAT_D24_UNORM_S8_UINT ||
        depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
      depth_aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
      depth_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }
    const VkImageMemoryBarrier2 depth_barrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .pNext = nullptr,
        .srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
        .srcAccessMask = VK_ACCESS_2_NONE,
        .dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
        .dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .oldLayout = depth_image_layout,
        .newLayout = depth_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = depth_image,
        .subresourceRange = {.aspectMask = depth_aspect,
                             .baseMipLevel = 0,
                             .levelCount = 1,
                             .baseArrayLayer = 0,
                             .layerCount = 1},
    };

    const VkDependencyInfo dep_depth{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .pNext = nullptr,
        .dependencyFlags = 0,
        .memoryBarrierCount = 0,
        .pMemoryBarriers = nullptr,
        .bufferMemoryBarrierCount = 0,
        .pBufferMemoryBarriers = nullptr,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &depth_barrier,
    };

    vkCmdPipelineBarrier2(frame->CommandBuffer, &dep_depth);
    depth_image_layout = depth_layout;
  }

  VkClearValue clear{};
  clear.color.float32[0] = kClearColor[0];
  clear.color.float32[1] = kClearColor[1];
  clear.color.float32[2] = kClearColor[2];
  clear.color.float32[3] = kClearColor[3];

  const VkRenderingAttachmentInfo color_attachment_clear{
      .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
      .pNext = nullptr,
      .imageView = frame->BackbufferView,
      .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      .resolveMode = VK_RESOLVE_MODE_NONE,
      .resolveImageView = VK_NULL_HANDLE,
      .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
      .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
      .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
      .clearValue = clear,
  };

  VkClearValue depth_clear{};
  depth_clear.depthStencil.depth = 1.0F;
  depth_clear.depthStencil.stencil = 0;

  const VkRenderingAttachmentInfo depth_attachment_clear{
      .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
      .pNext = nullptr,
      .imageView = depth_image_view,
      .imageLayout = depth_image_layout == VK_IMAGE_LAYOUT_UNDEFINED
                         ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL
                         : depth_image_layout,
      .resolveMode = VK_RESOLVE_MODE_NONE,
      .resolveImageView = VK_NULL_HANDLE,
      .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
      .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
      .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
      .clearValue = depth_clear,
  };

  const VkRenderingAttachmentInfo* stencil_attachment = nullptr;
  if (depth_format == VK_FORMAT_D24_UNORM_S8_UINT ||
      depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
    stencil_attachment = &depth_attachment_clear;
  }

  const VkRenderingInfo rendering_info_scene{
      .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
      .pNext = nullptr,
      .flags = 0,
      .renderArea = {.offset = {0, 0},
                     .extent = {static_cast<std::uint32_t>(wd->Width),
                                static_cast<std::uint32_t>(wd->Height)}},
      .layerCount = 1,
      .viewMask = 0,
      .colorAttachmentCount = 1,
      .pColorAttachments = &color_attachment_clear,
      .pDepthAttachment = &depth_attachment_clear,
      .pStencilAttachment = stencil_attachment,
  };

  vkCmdBeginRendering(frame->CommandBuffer, &rendering_info_scene);

  vkCmdBindPipeline(frame->CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, triangle_pipeline);

  if (scene_descriptor_set != VK_NULL_HANDLE) {
    vkCmdBindDescriptorSets(frame->CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            triangle_pipeline_layout, 0, 1, &scene_descriptor_set, 0, nullptr);
  }

  const VkViewport viewport{
      .x = 0.0F,
      .y = 0.0F,
      .width = static_cast<float>(wd->Width),
      .height = static_cast<float>(wd->Height),
      .minDepth = 0.0F,
      .maxDepth = 1.0F,
  };
  vkCmdSetViewport(frame->CommandBuffer, 0, 1, &viewport);

  const VkRect2D scissor{
      .offset = {0, 0},
      .extent = {static_cast<std::uint32_t>(wd->Width), static_cast<std::uint32_t>(wd->Height)},
  };
  vkCmdSetScissor(frame->CommandBuffer, 0, 1, &scissor);

  if (nanovdb_upper_count > 0) {
    vkCmdDrawMeshTasksEXT(frame->CommandBuffer, nanovdb_upper_count, 1, 1);
  }

  vkCmdEndRendering(frame->CommandBuffer);

  const VkRenderingAttachmentInfo color_attachment_load{
      .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
      .pNext = nullptr,
      .imageView = frame->BackbufferView,
      .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      .resolveMode = VK_RESOLVE_MODE_NONE,
      .resolveImageView = VK_NULL_HANDLE,
      .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
      .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
      .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
      .clearValue = clear,
  };

  const VkRenderingInfo rendering_info_ui{
      .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
      .pNext = nullptr,
      .flags = 0,
      .renderArea = {.offset = {0, 0},
                     .extent = {static_cast<std::uint32_t>(wd->Width),
                                static_cast<std::uint32_t>(wd->Height)}},
      .layerCount = 1,
      .viewMask = 0,
      .colorAttachmentCount = 1,
      .pColorAttachments = &color_attachment_load,
      .pDepthAttachment = nullptr,
      .pStencilAttachment = nullptr,
  };

  vkCmdBeginRendering(frame->CommandBuffer, &rendering_info_ui);
  ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), frame->CommandBuffer, VK_NULL_HANDLE);
  vkCmdEndRendering(frame->CommandBuffer);

  const VkImageMemoryBarrier2 barrier_to_present{
      .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
      .pNext = nullptr,
      .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
      .srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
      .dstStageMask = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
      .dstAccessMask = VK_ACCESS_2_NONE,
      .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
      .newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .image = frame->Backbuffer,
      .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                           .baseMipLevel = 0,
                           .levelCount = 1,
                           .baseArrayLayer = 0,
                           .layerCount = 1},
  };

  const VkDependencyInfo dep_to_present{
      .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
      .pNext = nullptr,
      .dependencyFlags = 0,
      .memoryBarrierCount = 0,
      .pMemoryBarriers = nullptr,
      .bufferMemoryBarrierCount = 0,
      .pBufferMemoryBarriers = nullptr,
      .imageMemoryBarrierCount = 1,
      .pImageMemoryBarriers = &barrier_to_present,
  };
  vkCmdPipelineBarrier2(frame->CommandBuffer, &dep_to_present);

  swapchain_image_layouts[image_index] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

  check_vk_result(vkEndCommandBuffer(frame->CommandBuffer));

  ImGui_ImplVulkanH_Window* wd2 = &main_window_data;
  ImGui_ImplVulkanH_FrameSemaphores* frame_semaphores2 =
      &wd2->FrameSemaphores[static_cast<int>(wd2->SemaphoreIndex)];

  const VkSemaphoreSubmitInfo wait_semaphore{
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
      .pNext = nullptr,
      .semaphore = frame_semaphores2->ImageAcquiredSemaphore,
      .value = 0,
      .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
      .deviceIndex = 0,
  };

  const VkCommandBufferSubmitInfo cmd_submit{
      .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
      .pNext = nullptr,
      .commandBuffer = frame->CommandBuffer,
      .deviceMask = 0x1,
  };

  const VkSemaphoreSubmitInfo signal_semaphore{
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
      .pNext = nullptr,
      .semaphore = render_complete_semaphores[image_index],
      .value = 0,
      .stageMask = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
      .deviceIndex = 0,
  };

  const VkSubmitInfo2 submit{
      .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .pNext = nullptr,
      .flags = 0,
      .waitSemaphoreInfoCount = 1,
      .pWaitSemaphoreInfos = &wait_semaphore,
      .commandBufferInfoCount = 1,
      .pCommandBufferInfos = &cmd_submit,
      .signalSemaphoreInfoCount = 1,
      .pSignalSemaphoreInfos = &signal_semaphore,
  };

  check_vk_result(vkQueueSubmit2(queue, 1, &submit, frame_fence));

  const VkPresentInfoKHR present{
      .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
      .pNext = nullptr,
      .waitSemaphoreCount = 1,
      .pWaitSemaphores = &render_complete_semaphores[image_index],
      .swapchainCount = 1,
      .pSwapchains = &wd->Swapchain,
      .pImageIndices = &image_index,
      .pResults = nullptr,
  };

  err = vkQueuePresentKHR(queue, &present);
  if (err == VK_ERROR_OUT_OF_DATE_KHR || err == VK_SUBOPTIMAL_KHR) {
    swapchain_rebuild = true;
  } else {
    check_vk_result(err);
  }

  current_frame = (current_frame + 1U) % kMaxFramesInFlight;
  wd->SemaphoreIndex = (wd->SemaphoreIndex + 1U) % wd->SemaphoreCount;
}

namespace {

void text_line(std::string_view text) {
  ImGui::TextUnformatted(text.data(), text.data() + text.size());
}

void bullet_line(std::string_view text) {
  ImGui::Bullet();
  ImGui::SameLine();
  text_line(text);
}

std::optional<SDL_JoystickID> find_first_gamepad() {
  int count = 0;
  SDL_JoystickID* ids = SDL_GetGamepads(&count);
  if (ids == nullptr || count <= 0) {
    if (ids != nullptr) {
      SDL_free(ids);
    }
    return std::nullopt;
  }
  const SDL_JoystickID first = ids[0];
  SDL_free(ids);
  return first;
}

float normalize_stick_axis(const Sint16 v) {
  constexpr float kStickAxisPositiveDenominator = 32767.0F;
  constexpr float kStickAxisNegativeDenominator = 32768.0F;

  if (v >= 0) {
    return static_cast<float>(v) / kStickAxisPositiveDenominator;
  }
  return static_cast<float>(v) / kStickAxisNegativeDenominator;
}

float normalize_trigger_axis(const Sint16 v) {
  constexpr float kTriggerAxisMax = 32767.0F;
  const float f = static_cast<float>(v) / kTriggerAxisMax;
  return std::clamp(f, 0.0F, 1.0F);
}

void render_gamepad_block() {
  const auto first_gamepad = find_first_gamepad();
  if (!first_gamepad.has_value()) {
    text_line("Gamepad: not detected");
    return;
  }

  SDL_Gamepad* pad = SDL_OpenGamepad(first_gamepad.value());
  if (pad == nullptr) {
    text_line("Gamepad: present but state unavailable");
    return;
  }

  text_line(std::format("Gamepad: present (id={})", static_cast<std::uint32_t>(first_gamepad.value())));

  const bool a = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH);
  const bool b = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST);
  const bool x = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_WEST);
  const bool y = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_NORTH);

  text_line(std::format("Buttons: A={} B={} X={} Y={}", a ? 1 : 0, b ? 1 : 0, x ? 1 : 0, y ? 1 : 0));

  const float lx = normalize_stick_axis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX));
  const float ly = normalize_stick_axis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY));
  text_line(std::format("Left stick: ({:.2f}, {:.2f})", lx, ly));

  const float rx = normalize_stick_axis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX));
  const float ry = normalize_stick_axis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY));
  text_line(std::format("Right stick: ({:.2f}, {:.2f})", rx, ry));

  const float lt = normalize_trigger_axis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
  const float rt = normalize_trigger_axis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
  text_line(std::format("Triggers: L={:.2f} R={:.2f}", lt, rt));

  SDL_CloseGamepad(pad);
}

}

void App::render_status_ui() {
  ImGui::Begin("NVVV");

  text_line(kProjectName);
  ImGui::Separator();
  text_line("Controls:");
  bullet_line("F11: Toggle fullscreen");
  bullet_line("ESC: Quit");
  bullet_line("Resize window: swapchain rebuild");

  ImGui::Separator();

  if (ImGui::Checkbox("VSync", &vsync_enabled)) {
    swapchain_rebuild = true;
  }

  if (ImGui::Checkbox("Auto-rotate camera", &auto_rotate_enabled)) {
    camera.on_auto_rotate_toggled(auto_rotate_enabled);
  }

  const char* present_mode_str = "Unknown";
  switch (main_window_data.PresentMode) {
    case VK_PRESENT_MODE_IMMEDIATE_KHR: present_mode_str = "Immediate (no vsync)"; break;
    case VK_PRESENT_MODE_MAILBOX_KHR: present_mode_str = "Mailbox (triple-buffer)"; break;
    case VK_PRESENT_MODE_FIFO_KHR: present_mode_str = "FIFO (vsync)"; break;
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR: present_mode_str = "FIFO Relaxed"; break;
    default: break;
  }
  text_line(std::format("Present mode: {}", present_mode_str));

  const ImGuiIO& io = ImGui::GetIO();
  text_line(std::format("Mouse pos: ({:.1f}, {:.1f})", io.MousePos.x, io.MousePos.y));
  text_line(std::format("FPS: {:.1f}", io.Framerate));

  ImGui::Separator();
  text_line("Camera:");
  bullet_line("Mouse: LMB drag orbit, Shift+LMB or MMB drag pan, Wheel zoom (Shift+Wheel pan).");
  bullet_line("Touch: 1 finger orbit, 2 fingers pan + pinch zoom.");
  bullet_line("Keyboard: WASD/QE pan, Arrow keys orbit, +/- zoom (Shift faster, Ctrl slower).");
  bullet_line("Gamepad: Left stick pan, Right stick orbit, Triggers zoom.");

  ImGui::Separator();
  text_line("Volume:");
  if (nanovdb_loaded_from_file) {
    text_line(std::format("Source: {}", nanovdb_loaded_path.string()));
  } else {
    text_line("Source: default");
  }
  text_line(std::format("Upper internal nodes: {}", nanovdb_upper_count));
  text_line(std::format("Lower internal nodes: {}", nanovdb_lower_count));
  text_line(std::format("NanoVDB bytes: {}", nanovdb_handle.bufferSize()));

  ImGui::Separator();
  text_line("Rendering:");
  bullet_line("Task+Mesh shaders: Task processes Upper nodes and dispatches visible Lower nodes.");
  bullet_line("Mesh emits AABB cubes (proxy geometry) per Lower node.");
  bullet_line("Fragment casts a camera ray through the node AABB (back-face proxy provides tMax), runs PNanoVDB HDDA, discards on miss, and writes correct hit depth.");
  bullet_line("Ray Query shadows using a TLAS built from the Lower-node cube instances.");

  render_gamepad_block();

  ImGui::End();
}

void App::handle_shortcuts() {
  const bool* keys = SDL_GetKeyboardState(nullptr);
  if (keys == nullptr) {
    return;
  }

  const bool f11_down = keys[SDL_SCANCODE_F11];
  if (f11_down && !prev_f11_down) {
    toggle_fullscreen();
  }
  prev_f11_down = f11_down;

  const bool esc_down = keys[SDL_SCANCODE_ESCAPE];
  if (esc_down && !prev_esc_down) {
    should_quit = true;
  }
  prev_esc_down = esc_down;
}

void App::begin_imgui_frame() {
  ImGui_ImplVulkan_NewFrame();
  ImGui_ImplSDL3_NewFrame();
  ImGui::NewFrame();
}

void App::main_loop() {
  create_triangle_pipeline();

  while (!should_quit) {
    camera.begin_frame();

    poll_events();

    handle_shortcuts();
    recreate_swapchain_if_needed();

    begin_imgui_frame();
    render_status_ui();

    ImGui::Render();
    draw_frame();
  }
}

void App::cleanup() {
  if (device != VK_NULL_HANDLE) {
    check_vk_result(vkDeviceWaitIdle(device));
  }

  camera.shutdown();

  if (device != VK_NULL_HANDLE) {
    destroy_sync_objects();
  }

  destroy_triangle_pipeline();

  if (device != VK_NULL_HANDLE) {
    destroy_depth_resources();
    destroy_scene_resources();
  }

  ImGui_ImplVulkan_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();

  if (imgui_descriptor_pool != VK_NULL_HANDLE) {
    vkDestroyDescriptorPool(device, imgui_descriptor_pool, nullptr);
    imgui_descriptor_pool = VK_NULL_HANDLE;
  }

  ImGui_ImplVulkanH_DestroyWindow(instance, device, &main_window_data, nullptr);

  if (device != VK_NULL_HANDLE) {
    vkDestroyDevice(device, nullptr);
    device = VK_NULL_HANDLE;
  }

  if (debug_messenger != VK_NULL_HANDLE) {
    if (vkDestroyDebugUtilsMessengerEXT != nullptr) {
      vkDestroyDebugUtilsMessengerEXT(instance, debug_messenger, nullptr);
    }
    debug_messenger = VK_NULL_HANDLE;
  }

  if (instance != VK_NULL_HANDLE) {
    vkDestroyInstance(instance, nullptr);
    instance = VK_NULL_HANDLE;
  }

  if (window != nullptr) {
    SDL_DestroyWindow(window);
    window = nullptr;
  }

  SDL_Quit();
}

int main(int argc, char** argv) {
  try {
    App app{};
    return app.run(argc, argv);
  } catch (const std::exception& ex) {
    log_error(std::format("Unhandled exception: {}", ex.what()));
  } catch (...) {
    log_error("Unhandled unknown exception.");
  }
  return EXIT_FAILURE;
}

// NOLINTEND(clang-analyzer-optin.core.EnumCastOutOfRange)
