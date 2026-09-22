#include "ros2sa/json_exporter.hpp"
#include "ros2sa/project_driver.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

namespace {
void usage() {
  std::cerr << "Usage: ros2_semantic_analyzer --project-root PATH --build-root PATH "
               "[--compile-commands FILE] --semantics FILE --output FILE\n"
               "       --build-root may be omitted when --compile-commands is supplied\n";
}
std::map<std::string, std::string> parse(int argc, char** argv) {
  std::map<std::string, std::string> values;
  for (int i = 1; i < argc; i += 2) {
    if (i + 1 >= argc || std::string(argv[i]).rfind("--", 0) != 0)
      throw std::invalid_argument("every option requires a value");
    if (!values.emplace(argv[i], argv[i + 1]).second)
      throw std::invalid_argument("duplicate option: " + std::string(argv[i]));
  }
  const std::set<std::string> allowed{"--project-root", "--build-root", "--compile-commands", "--semantics", "--output"};
  for (const auto& item : values) if (!allowed.count(item.first)) throw std::invalid_argument("unknown option: " + item.first);
  for (const auto* required : {"--project-root", "--semantics", "--output"})
    if (!values.count(required)) throw std::invalid_argument("missing required option: " + std::string(required));
  if (!values.count("--build-root") && !values.count("--compile-commands"))
    throw std::invalid_argument("one of --build-root or --compile-commands is required");
  return values;
}
}  // namespace

int main(int argc, char** argv) {
  try {
    const auto arguments = parse(argc, argv);
    const auto project_root = std::filesystem::path(arguments.at("--project-root"));
    if (!std::filesystem::is_directory(project_root)) throw std::invalid_argument("project root is not a directory");
    ros2sa::ProjectOptions options{project_root,
        arguments.count("--build-root") ? std::filesystem::path(arguments.at("--build-root")) : std::filesystem::path(),
        std::nullopt, arguments.at("--semantics")};
    if (const auto found = arguments.find("--compile-commands"); found != arguments.end())
      options.compilation_database = found->second;
    const auto model = ros2sa::ProjectDriver().analyze(options);
    const std::filesystem::path output = arguments.at("--output");
    const auto temporary = output.string() + ".tmp";
    {
      std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
      if (!stream) throw std::runtime_error("cannot create output: " + temporary);
      stream << ros2sa::export_json(model);
      if (!stream) throw std::runtime_error("cannot write output: " + temporary);
    }
    std::error_code error;
    std::filesystem::rename(temporary, output, error);
    if (error) {
      std::filesystem::remove(temporary);
      throw std::runtime_error("cannot publish output: " + error.message());
    }
    return 0;
  } catch (const std::exception& error) {
    usage();
    std::cerr << "error: " << error.what() << '\n';
    return 2;
  }
}
