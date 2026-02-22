// Compile with: c++ -std=c++17 -O2 waybar-via-helper.cpp -lhidapi-hidraw -o via-brightness-helper

#include <cstddef>

extern "C" {
struct hid_device_;
using hid_device = hid_device_;

struct hid_device_info {
  char* path;
  unsigned short vendor_id;
  unsigned short product_id;
  wchar_t* serial_number;
  unsigned short release_number;
  wchar_t* manufacturer_string;
  wchar_t* product_string;
  unsigned short usage_page;
  unsigned short usage;
  int interface_number;
  struct hid_device_info* next;
};

int hid_init(void);
int hid_exit(void);
hid_device_info* hid_enumerate(unsigned short vendor_id, unsigned short product_id);
void hid_free_enumeration(hid_device_info* devs);
hid_device* hid_open_path(const char* path);
int hid_write(hid_device* device, const unsigned char* data, size_t length);
int hid_read_timeout(hid_device* device, unsigned char* data, size_t length, int milliseconds);
void hid_close(hid_device* device);
}

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr uint16_t kViaUsagePage = 0xFF60;
constexpr uint16_t kViaUsage = 0x61;
constexpr size_t kRawReportSize = 32;

constexpr uint8_t kCmdSetValue = 0x07;
constexpr uint8_t kCmdGetValue = 0x08;
constexpr uint8_t kCmdUnhandled = 0xFF;
constexpr uint8_t kBrightnessId = 0x01;

constexpr int kReadTimeoutMs = 500;

const std::vector<uint8_t> kChannelsByPriority = {3, 2, 1, 5};

struct DeviceInfo {
  std::string path;
  uint16_t vendor_id;
  uint16_t product_id;
  std::string serial;
  std::string manufacturer;
  std::string product;
};

struct Options {
  bool list_devices = false;
  bool first_device = false;
  bool quiet = false;
  std::optional<std::string> device_selector;
  bool get_brightness = false;
  std::optional<std::string> set_brightness;
};

std::string ToNarrow(const wchar_t* wstr) {
  if (wstr == nullptr) {
    return "";
  }
  std::wstring ws(wstr);
  return std::string(ws.begin(), ws.end());
}

std::string ToHex4(uint16_t value) {
  std::ostringstream oss;
  oss << std::hex;
  oss.width(4);
  oss.fill('0');
  oss << static_cast<unsigned int>(value);
  return oss.str();
}

void PrintUsage(const char* argv0) {
  std::cerr
      << "Usage:\n"
      << "  " << argv0 << " --list\n"
      << "  " << argv0 << " [--first-device | --device <index|path>] "
      << "[--get-brightness | --set-brightness <num|+num|-num>]\n\n"
      << "Options:\n"
      << "  --first-device                  Use first compatible device\n"
      << "  --list                          List compatible devices\n"
      << "  -q, --quiet                     Suppress error messages\n"
      << "  --device <index|path>           Target a specific device\n"
      << "  --get-brightness                Print brightness in percent\n"
      << "  --set-brightness <num|+num|-num> Set absolute or relative brightness\n";
}

std::optional<int> ParseInt(const std::string& value) {
  if (value.empty()) {
    return std::nullopt;
  }

  char* end = nullptr;
  long parsed = std::strtol(value.c_str(), &end, 10);
  if (end == nullptr || *end != '\0') {
    return std::nullopt;
  }
  if (parsed < std::numeric_limits<int>::min() || parsed > std::numeric_limits<int>::max()) {
    return std::nullopt;
  }
  return static_cast<int>(parsed);
}

bool ParseArgs(int argc, char** argv, Options* options) {
  for (int i = 1; i < argc; ++i) {
    std::string arg(argv[i]);
    if (arg == "--list") {
      options->list_devices = true;
    } else if (arg == "--first-device") {
      options->first_device = true;
    } else if (arg == "-q" || arg == "--quiet") {
      options->quiet = true;
    } else if (arg == "--device") {
      if (i + 1 >= argc) {
        std::cerr << "Missing value for --device\n";
        return false;
      }
      options->device_selector = argv[++i];
    } else if (arg == "--get-brightness") {
      options->get_brightness = true;
    } else if (arg == "--set-brightness") {
      if (i + 1 >= argc) {
        std::cerr << "Missing value for --set-brightness\n";
        return false;
      }
      options->set_brightness = argv[++i];
    } else if (arg == "-h" || arg == "--help") {
      PrintUsage(argv[0]);
      std::exit(0);
    } else {
      std::cerr << "Unknown argument: " << arg << "\n";
      return false;
    }
  }

  if (options->first_device && options->device_selector.has_value()) {
    std::cerr << "Use either --first-device or --device, not both\n";
    return false;
  }
  if (options->get_brightness && options->set_brightness.has_value()) {
    std::cerr << "Use either --get-brightness or --set-brightness, not both\n";
    return false;
  }

  return true;
}

std::vector<DeviceInfo> EnumerateCompatibleDevices() {
  std::vector<DeviceInfo> devices;

  hid_device_info* head = hid_enumerate(0x0, 0x0);
  for (hid_device_info* cur = head; cur != nullptr; cur = cur->next) {
    if (cur->usage_page != kViaUsagePage || cur->usage != kViaUsage) {
      continue;
    }
    DeviceInfo info;
    info.path = cur->path == nullptr ? "" : cur->path;
    info.vendor_id = cur->vendor_id;
    info.product_id = cur->product_id;
    info.serial = ToNarrow(cur->serial_number);
    info.manufacturer = ToNarrow(cur->manufacturer_string);
    info.product = ToNarrow(cur->product_string);
    devices.push_back(std::move(info));
  }
  hid_free_enumeration(head);

  return devices;
}

void ListDevices(const std::vector<DeviceInfo>& devices) {
  for (size_t i = 0; i < devices.size(); ++i) {
    const auto& d = devices[i];
    std::cout << i << "\t"
              << "vid:pid=" << ToHex4(d.vendor_id) << ":" << ToHex4(d.product_id) << "\t"
              << "manufacturer=\"" << d.manufacturer << "\"\t"
              << "product=\"" << d.product << "\"\t"
              << "serial=\"" << d.serial << "\"\t"
              << "path=\"" << d.path << "\"\n";
  }
}

std::optional<DeviceInfo> SelectDevice(const std::vector<DeviceInfo>& devices, const Options& opts) {
  if (devices.empty()) {
    return std::nullopt;
  }

  if (opts.first_device || !opts.device_selector.has_value()) {
    return devices.front();
  }

  const std::string selector = *opts.device_selector;
  if (auto maybe_index = ParseInt(selector); maybe_index.has_value()) {
    const int index = *maybe_index;
    if (index >= 0 && static_cast<size_t>(index) < devices.size()) {
      return devices[static_cast<size_t>(index)];
    }
  }

  for (const auto& dev : devices) {
    if (dev.path == selector) {
      return dev;
    }
  }
  return std::nullopt;
}

std::optional<std::vector<uint8_t>> SendViaCommand(const DeviceInfo& device, const std::vector<uint8_t>& command) {
  hid_device* handle = hid_open_path(device.path.c_str());
  if (handle == nullptr) {
    return std::nullopt;
  }

  std::vector<uint8_t> request(1 + kRawReportSize, 0);
  const size_t copy_size = std::min(command.size(), kRawReportSize);
  std::copy(command.begin(), command.begin() + static_cast<std::ptrdiff_t>(copy_size), request.begin() + 1);

  if (hid_write(handle, request.data(), request.size()) < 0) {
    hid_close(handle);
    return std::nullopt;
  }

  std::vector<uint8_t> response(kRawReportSize, 0);
  int bytes_read = hid_read_timeout(handle, response.data(), response.size(), kReadTimeoutMs);
  hid_close(handle);
  if (bytes_read <= 0) {
    return std::nullopt;
  }

  return response;
}

std::optional<uint8_t> DetectBrightnessChannel(const DeviceInfo& device) {
  for (uint8_t channel : kChannelsByPriority) {
    auto response = SendViaCommand(device, {kCmdGetValue, channel, kBrightnessId});
    if (response.has_value() && !response->empty() && (*response)[0] != kCmdUnhandled) {
      return channel;
    }
  }
  return std::nullopt;
}

std::optional<int> GetBrightness(const DeviceInfo& device, uint8_t channel) {
  auto response = SendViaCommand(device, {kCmdGetValue, channel, kBrightnessId});
  if (!response.has_value() || response->size() < 4 || (*response)[0] == kCmdUnhandled) {
    return std::nullopt;
  }
  const int raw = static_cast<int>((*response)[3]);
  return static_cast<int>(std::lround(raw * 100.0 / 255.0));
}

bool SetBrightness(const DeviceInfo& device, uint8_t channel, int percent) {
  percent = std::clamp(percent, 0, 100);
  const int raw = static_cast<int>(std::lround(percent * 255.0 / 100.0));
  auto response = SendViaCommand(device, {kCmdSetValue, channel, kBrightnessId, static_cast<uint8_t>(raw)});
  return response.has_value();
}

std::optional<int> ComputeTargetBrightness(const std::string& spec, int current) {
  if (spec.empty()) {
    return std::nullopt;
  }

  if (spec[0] == '+' || spec[0] == '-') {
    auto delta = ParseInt(spec);
    if (!delta.has_value()) {
      return std::nullopt;
    }
    return current + *delta;
  }

  return ParseInt(spec);
}

void PrintError(const Options& opts, const std::string& message) {
  if (!opts.quiet) {
    std::cerr << message << "\n";
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (hid_init() != 0) {
    std::cerr << "Failed to initialize hidapi\n";
    return 1;
  }

  Options opts;
  if (!ParseArgs(argc, argv, &opts)) {
    PrintUsage(argv[0]);
    hid_exit();
    return 2;
  }

  auto devices = EnumerateCompatibleDevices();

  if (opts.list_devices) {
    ListDevices(devices);
    hid_exit();
    return 0;
  }

  if (!opts.get_brightness && !opts.set_brightness.has_value()) {
    PrintError(opts, "Choose one operation: --get-brightness or --set-brightness");
    if (!opts.quiet) {
      PrintUsage(argv[0]);
    }
    hid_exit();
    return 2;
  }

  auto selected = SelectDevice(devices, opts);
  if (!selected.has_value()) {
    PrintError(opts, "No matching compatible device found");
    hid_exit();
    return 1;
  }

  auto channel = DetectBrightnessChannel(*selected);
  if (!channel.has_value()) {
    PrintError(opts, "Selected device does not expose a supported brightness channel");
    hid_exit();
    return 1;
  }

  if (opts.get_brightness) {
    auto value = GetBrightness(*selected, *channel);
    if (!value.has_value()) {
      PrintError(opts, "Failed to read brightness");
      hid_exit();
      return 1;
    }
    std::cout << *value << "\n";
    hid_exit();
    return 0;
  }

  auto current = GetBrightness(*selected, *channel);
  if (!current.has_value()) {
    PrintError(opts, "Failed to read current brightness");
    hid_exit();
    return 1;
  }

  auto target = ComputeTargetBrightness(*opts.set_brightness, *current);
  if (!target.has_value()) {
    PrintError(opts, std::string("Invalid --set-brightness value: ") + *opts.set_brightness);
    hid_exit();
    return 2;
  }

  if (!SetBrightness(*selected, *channel, *target)) {
    PrintError(opts, "Failed to set brightness");
    hid_exit();
    return 1;
  }

  auto updated = GetBrightness(*selected, *channel);
  if (updated.has_value()) {
    std::cout << *updated << "\n";
  }

  hid_exit();
  return 0;
}
