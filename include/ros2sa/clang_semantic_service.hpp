#pragma once

#include "ros2sa/global_symbol_index.hpp"
#include "ros2sa/model.hpp"
#include "ros2sa/abstract_object.hpp"
#include "ros2sa/lock_semantic_model.hpp"

#include <string>
#include <optional>
#include <utility>
#include <vector>

namespace clang::tooling { class CompilationDatabase; }

namespace ros2sa {
struct IncludeFact { std::string translation_unit, included_file; SourceLocation location; };
struct CallFact { std::string caller_usr; std::string callee_usr; SourceLocation location; };
enum class CppAccessKind { read, write, read_write };
struct CppFunctionFact {
  std::string usr;
  std::string qualified_name;
  SourceLocation location;
  bool is_definition = false;
};
struct CppCallSiteFact {
  std::string caller_usr;
  std::string callee_usr;
  SourceLocation location;
  std::string program_point_key;
  std::optional<RelativeObjectPath> receiver;
  std::vector<RelativeObjectPath> arguments;
  bool indirect = false;
};
struct CppMemoryAccessFact {
  std::string function_usr;
  RelativeObjectPath object;
  CppAccessKind kind = CppAccessKind::read;
  SourceLocation location;
  std::string program_point_key;
};
struct CppLockEventFact {
  std::string function_usr;
  RelativeObjectPath object;
  AbstractLockOperation operation;
  std::string owner_id;
  std::string source_owner_id;
  std::string target_owner_id;
  SourceLocation location;
  std::string program_point_key;
  bool recursive = false;
  bool owner_semantics = false;
  // Multiple events at one point marked as alternatives represent mutually
  // exclusive object bindings, not simultaneous lock effects.
  bool alternative_binding = false;
  bool move_assignment = false;
};
struct CppAddressTakenFact {
  std::string function_usr;
  std::string target_usr;
  SourceLocation location;
};
struct CppControlFlowFact {
  std::string function_usr;
  std::vector<std::string> program_points;
  std::vector<std::pair<std::string, std::string>> edges;
  std::string entry_key;
  std::string exit_key;
};
struct CppProjectFacts {
  std::vector<IncludeFact> includes;
  std::vector<CallFact> calls;
  std::vector<CppFunctionFact> functions;
  std::vector<CppCallSiteFact> call_sites;
  std::vector<CppMemoryAccessFact> memory_accesses;
  std::vector<CppLockEventFact> lock_events;
  std::vector<CppAddressTakenFact> address_taken;
  std::vector<CppControlFlowFact> control_flows;
};

class ClangSemanticService {
 public:
  int collect(const clang::tooling::CompilationDatabase& database,
              const std::vector<std::string>& sources,
              const std::string& project_root,
              GlobalSymbolIndex& symbols,
              CppProjectFacts& facts) const;
};
}  // namespace ros2sa
