#include "retro_runner.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace kk {

namespace {

constexpr const char* kScummVmConfigDir = "/storage/.config/scummvm";
constexpr const char* kScummVmDefaultConfigDir = "/usr/config/scummvm";
constexpr const char* kScummVmGamesDir = "/storage/.config/scummvm/games";
constexpr const char* kScummVmIniPath = "/storage/.config/scummvm/scummvm.ini";
constexpr const char* kScummVmBin = "/usr/bin/scummvm";

std::string TrimStr(std::string s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  return s;
}

std::string NormalizeDirPath(const std::string& p) {
  std::error_code ec;
  fs::path fp(p);
  fs::path canon = fs::weakly_canonical(fp, ec);
  std::string out = (ec ? fp.lexically_normal() : canon).string();
  while (out.size() > 1 && out.back() == '/') out.pop_back();
  return out;
}

std::string EscapeForDoubleQuotes(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (char c : s) {
    if (c == '\\' || c == '"' || c == '$' || c == '`') out.push_back('\\');
    out.push_back(c);
  }
  return out;
}

std::string SanitizeStubBasename(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  for (char c : raw) {
    unsigned char uc = static_cast<unsigned char>(c);
    if (uc < 32 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
        c == '"' || c == '<' || c == '>' || c == '|' || c == '\'') {
      continue;
    }
    out.push_back(c);
  }
  out = TrimStr(out);
  return out.empty() ? "game" : out;
}

int RunCommandQuiet(const std::vector<std::string>& args) {
  if (args.empty()) return -1;
  std::vector<std::string> copy = args;
  std::vector<char*> argv;
  argv.reserve(copy.size() + 1);
  for (auto& a : copy) argv.push_back(a.data());
  argv.push_back(nullptr);

  pid_t pid = fork();
  if (pid < 0) return -1;
  if (pid == 0) {
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      dup2(devnull, STDOUT_FILENO);
      dup2(devnull, STDERR_FILENO);
      close(devnull);
    }
    execvp(argv[0], argv.data());
    _exit(127);
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno == EINTR) continue;
    return -1;
  }
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return -1;
}

bool FindScummVmIniTargetForPath(const std::string& norm_dir,
                                 std::string* out_target_id,
                                 std::string* out_description) {
  std::ifstream in(kScummVmIniPath);
  if (!in) return false;
  std::string cur_sec;
  std::string cur_path;
  std::string cur_desc;
  auto check_section = [&]() -> bool {
    if (cur_sec.empty() || cur_sec == "scummvm" || cur_path.empty()) return false;
    if (NormalizeDirPath(cur_path) == norm_dir) {
      if (out_target_id) *out_target_id = cur_sec;
      if (out_description) *out_description = cur_desc;
      return true;
    }
    return false;
  };

  std::string line;
  while (std::getline(in, line)) {
    std::string t = TrimStr(line);
    if (t.empty() || t[0] == '#' || t[0] == ';') continue;
    if (t.front() == '[' && t.back() == ']' && t.size() > 2) {
      if (check_section()) return true;
      cur_sec = TrimStr(t.substr(1, t.size() - 2));
      cur_path.clear();
      cur_desc.clear();
      continue;
    }
    auto eq = t.find('=');
    if (eq == std::string::npos) continue;
    std::string k = TrimStr(t.substr(0, eq));
    std::string v = TrimStr(t.substr(eq + 1));
    if (k == "path") cur_path = v;
    else if (k == "description") cur_desc = v;
  }
  return check_section();
}

std::string ExtractStubPath(const std::string& stub_file) {
  std::ifstream in(stub_file);
  if (!in) return "";
  std::string content;
  std::getline(in, content);
  auto p1 = content.find("--path=\"");
  if (p1 == std::string::npos) return "";
  p1 += 8;
  std::string out;
  for (size_t i = p1; i < content.size(); ++i) {
    if (content[i] == '\\' && i + 1 < content.size()) {
      out.push_back(content[++i]);
      continue;
    }
    if (content[i] == '"') break;
    out.push_back(content[i]);
  }
  return out;
}

}  // namespace

bool RetroRunner::EnsureScummVmStub(const std::string& game_dir,
                                    std::string* out_stub_path,
                                    std::string* out_error) {
  std::error_code ec;
  if (!fs::exists(game_dir, ec) || !fs::is_directory(game_dir, ec)) {
    if (out_error) *out_error = "ScummVM game folder not found: " + game_dir;
    return false;
  }

  std::string norm_dir = NormalizeDirPath(game_dir);

  // Seed /storage/.config/scummvm from /usr/config/scummvm on first use (matches start_scummvm.sh)
  if (!fs::exists(kScummVmConfigDir, ec)) {
    fs::create_directories(kScummVmConfigDir, ec);
    if (fs::exists(kScummVmDefaultConfigDir, ec) && fs::is_directory(kScummVmDefaultConfigDir, ec)) {
      fs::copy(kScummVmDefaultConfigDir, kScummVmConfigDir,
               fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
    }
  }
  fs::create_directories(kScummVmGamesDir, ec);

  // Look up target ID in scummvm.ini; if not registered yet, run `scummvm --add --path=<dir> --recursive`
  std::string target_id;
  std::string description;
  if (!FindScummVmIniTargetForPath(norm_dir, &target_id, &description)) {
    if (!fs::exists(kScummVmBin, ec)) {
      if (out_error) *out_error = "ScummVM binary not found: " + std::string(kScummVmBin);
      return false;
    }
    RunCommandQuiet({kScummVmBin, "--add", "--path=" + norm_dir, "--recursive"});
    if (!FindScummVmIniTargetForPath(norm_dir, &target_id, &description)) {
      if (out_error) {
        *out_error = "ScummVM could not detect a supported game inside " +
                     fs::path(norm_dir).filename().string();
      }
      return false;
    }
  }

  // Reuse an existing stub pointing at this exact game directory if present
  std::string stub_path;
  if (fs::exists(kScummVmGamesDir, ec)) {
    for (const auto& entry : fs::directory_iterator(kScummVmGamesDir, ec)) {
      if (!entry.is_regular_file(ec)) continue;
      if (entry.path().extension() != ".scummvm") continue;
      std::string sp = ExtractStubPath(entry.path().string());
      if (!sp.empty() && NormalizeDirPath(sp) == norm_dir) {
        stub_path = entry.path().string();
        break;
      }
    }
  }

  if (stub_path.empty()) {
    std::string label = description;
    auto paren = label.find(" (");
    if (paren != std::string::npos) label = label.substr(0, paren);
    if (label.empty()) label = fs::path(norm_dir).filename().string();
    std::string base = SanitizeStubBasename(label) + " (" + SanitizeStubBasename(target_id) + ")";
    stub_path = (fs::path(kScummVmGamesDir) / (base + ".scummvm")).string();
  }

  std::string stub_line = "--path=\"" + EscapeForDoubleQuotes(norm_dir) + "\" " + target_id + "\n";
  std::string tmp_path = stub_path + ".tmp";
  {
    std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
    if (!out) {
      if (out_error) *out_error = "Could not write ScummVM launcher stub: " + stub_path;
      return false;
    }
    out << stub_line;
  }
  fs::rename(tmp_path, stub_path, ec);
  if (ec) {
    fs::remove(tmp_path, ec);
    if (out_error) *out_error = "Could not finalize ScummVM launcher stub: " + ec.message();
    return false;
  }

  // Sync scummvm.ini to /storage/roms/bios/scummvm.ini when present (matches start_scummvm.sh add)
  fs::path bios_dir("/storage/roms/bios");
  if (fs::exists(bios_dir, ec) && fs::is_directory(bios_dir, ec) && fs::exists(kScummVmIniPath, ec)) {
    fs::copy_file(kScummVmIniPath, bios_dir / "scummvm.ini",
                  fs::copy_options::overwrite_existing, ec);
  }

  if (out_stub_path) *out_stub_path = stub_path;
  return true;
}

void RetroRunner::RemoveScummVmRegistration(const std::string& game_dir) {
  if (game_dir.empty()) return;
  std::string norm_dir = NormalizeDirPath(game_dir);
  std::error_code ec;

  // Remove any .scummvm stub pointing to this game directory
  if (fs::exists(kScummVmGamesDir, ec) && fs::is_directory(kScummVmGamesDir, ec)) {
    for (const auto& entry : fs::directory_iterator(kScummVmGamesDir, ec)) {
      if (!entry.is_regular_file(ec)) continue;
      if (entry.path().extension() != ".scummvm") continue;
      std::string sp = ExtractStubPath(entry.path().string());
      if (!sp.empty() && NormalizeDirPath(sp) == norm_dir) {
        fs::remove(entry.path(), ec);
      }
    }
  }

  // Strip the matching [target_id] section from scummvm.ini (atomic rewrite)
  if (!fs::exists(kScummVmIniPath, ec)) return;
  std::ifstream in(kScummVmIniPath);
  if (!in) return;
  std::vector<std::string> lines;
  std::string line;
  while (std::getline(in, line)) lines.push_back(line);
  in.close();

  std::vector<std::string> kept;
  bool changed = false;
  size_t i = 0;
  while (i < lines.size()) {
    std::string t = TrimStr(lines[i]);
    if (t.size() > 2 && t.front() == '[' && t.back() == ']') {
      std::string sec = TrimStr(t.substr(1, t.size() - 2));
      size_t j = i + 1;
      bool matches = false;
      while (j < lines.size()) {
        std::string tj = TrimStr(lines[j]);
        if (tj.size() > 2 && tj.front() == '[' && tj.back() == ']') break;
        auto eq = tj.find('=');
        if (sec != "scummvm" && eq != std::string::npos &&
            TrimStr(tj.substr(0, eq)) == "path") {
          if (NormalizeDirPath(TrimStr(tj.substr(eq + 1))) == norm_dir) {
            matches = true;
          }
        }
        ++j;
      }
      if (matches) {
        changed = true;
        i = j;
        continue;
      }
      for (size_t k = i; k < j; ++k) kept.push_back(lines[k]);
      i = j;
    } else {
      kept.push_back(lines[i]);
      ++i;
    }
  }

  if (changed) {
    std::string tmp = std::string(kScummVmIniPath) + ".tmp";
    {
      std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
      if (out) {
        for (const auto& l : kept) out << l << "\n";
      }
    }
    fs::rename(tmp, kScummVmIniPath, ec);
  }
}

int RetroRunner::RunBlocking(const std::string& rom_path,
                             const std::string& system_id,
                             const std::string& emulator,
                             const std::string& core,
                             std::string* out_error) {
  const std::string runner = "/usr/bin/runemu.sh";
  if (!fs::exists(runner)) {
    if (out_error) *out_error = "Emulator launcher not found: " + runner;
    return -1;
  }
  if (!fs::exists(rom_path)) {
    if (out_error) *out_error = "ROM file not found: " + rom_path;
    return -1;
  }

  std::string effective_rom = rom_path;
  std::error_code ec;
  if (system_id == "scummvm" && fs::is_directory(rom_path, ec)) {
    std::string stub_path;
    if (!EnsureScummVmStub(rom_path, &stub_path, out_error)) {
      return -1;
    }
    effective_rom = stub_path;
  }

  std::vector<std::string> args = {
      runner,
      effective_rom,
      "-P" + system_id,
      "--core=" + core,
      "--emulator=" + emulator,
      "--controllers=",
  };

  std::fprintf(stderr, "[retro] launching: %s \"%s\" -P%s --core=%s --emulator=%s\n",
               runner.c_str(), effective_rom.c_str(), system_id.c_str(),
               core.c_str(), emulator.c_str());
  std::fflush(stderr);

  std::vector<char*> argv;
  argv.reserve(args.size() + 1);
  for (auto& a : args) argv.push_back(a.data());
  argv.push_back(nullptr);

  pid_t pid = fork();
  if (pid < 0) {
    if (out_error) *out_error = "Failed to fork emulator launcher";
    return -1;
  }
  if (pid == 0) {
    int logfd = open("/tmp/retro-launch.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (logfd >= 0) {
      dup2(logfd, STDOUT_FILENO);
      dup2(logfd, STDERR_FILENO);
      close(logfd);
    }
    execvp(argv[0], argv.data());
    _exit(127);
  }

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno == EINTR) continue;
    return -1;
  }

  int rc = 0;
  if (WIFEXITED(status)) rc = WEXITSTATUS(status);
  else if (WIFSIGNALED(status)) rc = 128 + WTERMSIG(status);
  std::fprintf(stderr, "[retro] emulator exited rc=%d\n", rc);
  std::fflush(stderr);
  return rc;
}

}  // namespace kk
