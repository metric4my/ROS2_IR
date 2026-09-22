#include "ros2sa/interprocedural_lockset.hpp"

#include "ros2sa/lockset_analysis.hpp"

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

namespace ros2sa {
namespace {
std::string part(const std::string& value) {
  return std::to_string(value.size()) + ":" + value + ";";
}

std::string bindings_key(const ObjectBindingEnvironment& bindings) {
  std::ostringstream out;
  out << "this=" << part(bindings.receiver ? bindings.receiver->stable_key() : "");
  for (const auto& parameter : bindings.parameters)
    out << parameter.first << '=' << part(parameter.second.stable_key());
  return out.str();
}

std::string context_key(const std::string& function, const LockState& entry,
                        const ObjectBindingEnvironment& bindings) {
  return part(function) + part(entry.canonical_key()) + bindings_key(bindings);
}

std::string context_id(const std::string& key) {
  // The complete canonical key is deliberately retained. Stable-ID assignment
  // for exported records is a later presentation concern.
  return key;
}

RelativeObjectPath concrete_path(const AbstractObjectIdentity& object) {
  RelativeObjectPath path;
  path.base = FormalObjectBase::concrete(object.base);
  path.fields = object.fields;
  return path;
}

AbstractObjectIdentity bind(const RelativeObjectPath& path,
                            const ObjectBindingEnvironment& environment) {
  return bind_object_path(path, environment);
}

ObjectBindingEnvironment call_bindings(
    const CppCallSiteFact& call,
    const ObjectBindingEnvironment& caller_bindings) {
  ObjectBindingEnvironment result;
  if (call.receiver) result.receiver = bind(*call.receiver, caller_bindings);
  for (std::size_t index = 0; index < call.arguments.size(); ++index)
    result.parameters.emplace(index, bind(call.arguments[index], caller_bindings));
  return result;
}

std::string call_order_key(const CppCallSiteFact& call,
                           const ObjectBindingEnvironment& caller_bindings) {
  std::ostringstream out;
  out << part(call.callee_usr) << part(call.location.file)
      << call.location.line << ':' << call.location.column << ';';
  out << part(call.receiver
                  ? bind(*call.receiver, caller_bindings).stable_key()
                  : "");
  for (const auto& argument : call.arguments)
    out << part(bind(argument, caller_bindings).stable_key());
  return out.str();
}

std::string access_identity(const std::string& point,
                            const AbstractObjectIdentity& object,
                            CppAccessKind kind,
                            const SourceLocation& location) {
  return part(point) + part(object.stable_key()) +
         std::to_string(static_cast<int>(kind)) + ":" +
         part(location.file) + std::to_string(location.line) + ":" +
         std::to_string(location.column);
}

std::string observation_identity(const InterproceduralObservation& item) {
  return access_identity(item.program_point_key, item.object, item.kind,
                         item.location) + part(item.state.canonical_key());
}

bool same_object(const std::optional<AbstractObjectIdentity>& left,
                 const std::optional<AbstractObjectIdentity>& right) {
  if (!left || !right) return !left && !right;
  return left->stable_key() == right->stable_key();
}

ObjectBindingEnvironment merge_bindings(const ObjectBindingEnvironment& left,
                                        const ObjectBindingEnvironment& right,
                                        bool& degraded) {
  ObjectBindingEnvironment result;
  if (same_object(left.receiver, right.receiver)) result.receiver = left.receiver;
  else if (left.receiver || right.receiver) degraded = true;
  std::set<std::size_t> indices;
  for (const auto& item : left.parameters) indices.insert(item.first);
  for (const auto& item : right.parameters) indices.insert(item.first);
  for (const auto index : indices) {
    const auto a = left.parameters.find(index), b = right.parameters.find(index);
    if (a != left.parameters.end() && b != right.parameters.end() &&
        a->second.stable_key() == b->second.stable_key())
      result.parameters.emplace(index, a->second);
    else
      degraded = true;
  }
  return result;
}

struct Context {
  std::string function;
  LockState entry;
  ObjectBindingEnvironment bindings;
  LockState exit;
  std::vector<InterproceduralObservation> observations;
  bool capped = false;
};

struct ContextTable {
  std::map<std::string, std::vector<Context>> by_function;
  std::set<std::string> overflowed_functions;
};

std::size_t ensure_context(ContextTable& table, const std::string& function,
                           LockState entry, ObjectBindingEnvironment bindings,
                           std::size_t limit, bool& changed) {
  auto& contexts = table.by_function[function];
  const auto key = context_key(function, entry, bindings);
  for (std::size_t i = 0; i < contexts.size(); ++i)
    if (context_key(function, contexts[i].entry, contexts[i].bindings) == key)
      return i;

  const auto effective_limit = std::max<std::size_t>(1, limit);
  if (!table.overflowed_functions.count(function) &&
      contexts.size() < effective_limit) {
    contexts.push_back({function, entry, bindings, entry, {}, false});
    changed = true;
    return contexts.size() - 1;
  }

  // Once the cap is exceeded, collapse every context for the function into
  // one monotone overflow context. Keeping an arbitrary exact subset would
  // make the result depend on which CFG edge happened to be visited first.
  auto merged = entry;
  auto merged_bindings = bindings;
  for (const auto& prior : contexts) {
    merged = join(merged, prior.entry);
    bool ignored = false;
    merged_bindings = merge_bindings(merged_bindings, prior.bindings, ignored);
  }
  merged.degrade_precision();
  const auto unchanged = contexts.size() == 1 && contexts[0].capped &&
      merged.canonical_key() == contexts[0].entry.canonical_key() &&
      bindings_key(merged_bindings) == bindings_key(contexts[0].bindings);
  if (!unchanged) {
    contexts = {{function, merged, merged_bindings, merged, {}, true}};
    changed = true;
  }
  table.overflowed_functions.insert(function);
  return 0;
}

std::vector<std::vector<std::string>> call_graph_sccs(
    const std::set<std::string>& functions,
    const std::vector<CppCallSiteFact>& calls) {
  std::map<std::string, std::vector<std::string>> edges;
  for (const auto& function : functions) edges[function];
  for (const auto& call : calls)
    if (!call.indirect && functions.count(call.caller_usr) &&
        functions.count(call.callee_usr))
      edges[call.caller_usr].push_back(call.callee_usr);
  for (auto& item : edges) {
    std::sort(item.second.begin(), item.second.end());
    item.second.erase(std::unique(item.second.begin(), item.second.end()),
                      item.second.end());
  }

  int next = 0;
  std::map<std::string, int> index, low;
  std::vector<std::string> stack;
  std::set<std::string> on_stack;
  std::vector<std::vector<std::string>> result;
  std::function<void(const std::string&)> visit = [&](const std::string& node) {
    index[node] = low[node] = next++;
    stack.push_back(node); on_stack.insert(node);
    for (const auto& successor : edges[node]) {
      if (!index.count(successor)) { visit(successor); low[node] = std::min(low[node], low[successor]); }
      else if (on_stack.count(successor)) low[node] = std::min(low[node], index[successor]);
    }
    if (low[node] != index[node]) return;
    std::vector<std::string> component;
    while (!stack.empty()) {
      auto member = stack.back(); stack.pop_back(); on_stack.erase(member);
      component.push_back(member);
      if (member == node) break;
    }
    std::sort(component.begin(), component.end());
    result.push_back(std::move(component));
  };
  for (const auto& function : functions) if (!index.count(function)) visit(function);
  std::reverse(result.begin(), result.end());
  return result;
}

struct Evaluation {
  LockState exit;
  std::vector<InterproceduralObservation> observations;
};

Evaluation evaluate(const Context& context, const CppControlFlowFact& cfg,
                    const CppProjectFacts& facts, ContextTable& contexts,
                    const std::set<std::string>& cfg_functions,
                    std::size_t context_limit, bool& contexts_changed) {
  std::map<std::string, std::vector<std::string>> successors;
  std::map<std::string, std::vector<const CppLockEventFact*>> events;
  std::map<std::string, std::vector<const CppCallSiteFact*>> calls;
  std::map<std::string, std::vector<const CppMemoryAccessFact*>> accesses;
  for (const auto& edge : cfg.edges) successors[edge.first].push_back(edge.second);
  for (const auto& event : facts.lock_events)
    if (event.function_usr == context.function) events[event.program_point_key].push_back(&event);
  for (const auto& call : facts.call_sites)
    if (call.caller_usr == context.function && !call.indirect &&
        cfg_functions.count(call.callee_usr))
      calls[call.program_point_key].push_back(&call);
  for (const auto& access : facts.memory_accesses)
    if (access.function_usr == context.function) accesses[access.program_point_key].push_back(&access);
  for (auto& item : calls)
    std::sort(item.second.begin(), item.second.end(),
              [&context](const auto* a, const auto* b) {
                return call_order_key(*a, context.bindings) <
                       call_order_key(*b, context.bindings);
              });

  std::map<std::string, LockState> entries;
  std::deque<std::string> pending;
  entries.emplace(cfg.entry_key, context.entry); pending.push_back(cfg.entry_key);
  std::map<std::string, InterproceduralObservation> observations;
  while (!pending.empty()) {
    const auto point = pending.front(); pending.pop_front();
    auto state = entries.at(point);
    for (const auto* item : accesses[point]) {
      const auto object = bind(item->object, context.bindings);
      const auto key = access_identity(point, object, item->kind, item->location);
      const auto found = observations.find(key);
      if (found == observations.end())
        observations.emplace(key, InterproceduralObservation{
            context.function, "", point, object, item->kind, item->location, state});
      else
        found->second.state = join(found->second.state, state);
    }

    std::vector<CppLockEventFact> bound_events;
    std::vector<const CppLockEventFact*> event_ptrs;
    for (const auto* event : events[point]) {
      bound_events.push_back(*event);
      bound_events.back().object = concrete_path(bind(event->object, context.bindings));
    }
    for (const auto& event : bound_events) event_ptrs.push_back(&event);
    state = LocksetAnalysis::transfer_point(event_ptrs, state);

    for (const auto* call : calls[point]) {
      auto bindings = call_bindings(*call, context.bindings);
      const auto index = ensure_context(contexts, call->callee_usr, state,
                                        bindings, context_limit, contexts_changed);
      const auto found = contexts.by_function.find(call->callee_usr);
      if (found != contexts.by_function.end() && index < found->second.size())
        state = found->second[index].exit;
    }
    for (const auto& successor : successors[point]) {
      const auto found = entries.find(successor);
      if (found == entries.end()) { entries.emplace(successor, state); pending.push_back(successor); }
      else {
        auto merged = join(found->second, state);
        if (merged.canonical_key() != found->second.canonical_key()) {
          found->second = std::move(merged); pending.push_back(successor);
        }
      }
    }
  }
  Evaluation result;
  const auto exit = entries.find(cfg.exit_key);
  result.exit = exit == entries.end() ? context.entry : exit->second;
  for (auto& item : observations) result.observations.push_back(std::move(item.second));
  return result;
}
}  // namespace

InterproceduralLocksetAnalysis::InterproceduralLocksetAnalysis(
    InterproceduralLocksetConfig config) : config_(config) {}

InterproceduralLocksetResult InterproceduralLocksetAnalysis::analyze(
    const CppProjectFacts& facts,
    const std::vector<RootLocksetContext>& roots) const {
  std::map<std::string, const CppControlFlowFact*> cfgs;
  std::set<std::string> functions;
  for (const auto& cfg : facts.control_flows) { cfgs[cfg.function_usr] = &cfg; functions.insert(cfg.function_usr); }
  const auto sccs = call_graph_sccs(functions, facts.call_sites);
  std::vector<std::string> order;
  for (const auto& scc : sccs) order.insert(order.end(), scc.begin(), scc.end());

  auto sorted_roots = roots;
  std::sort(sorted_roots.begin(), sorted_roots.end(), [](const auto& a, const auto& b) {
    return context_key(a.function_id, a.entry_state, a.bindings) <
           context_key(b.function_id, b.entry_state, b.bindings);
  });
  ContextTable contexts;
  bool seeded = false;
  for (const auto& root : sorted_roots)
    ensure_context(contexts, root.function_id, root.entry_state, root.bindings,
                   config_.context_limit_per_function, seeded);

  bool changed = true;
  while (changed) {
    changed = false;
    for (const auto& function : order) {
      const auto cfg = cfgs.find(function);
      if (cfg == cfgs.end()) continue;
      // Context creation can extend this vector while evaluating callees, but
      // not the current function except through recursion. Indexing avoids
      // retaining invalid references across ensure_context.
      for (std::size_t index = 0;
           index < contexts.by_function[function].size(); ++index) {
        const auto snapshot = contexts.by_function[function][index];
        const auto snapshot_key = context_key(snapshot.function, snapshot.entry,
                                              snapshot.bindings);
        bool contexts_changed = false;
        auto evaluated = evaluate(snapshot, *cfg->second, facts, contexts,
                                  functions,
                                  config_.context_limit_per_function,
                                  contexts_changed);
        auto& current = contexts.by_function[function];
        const auto target_it = std::find_if(
            current.begin(), current.end(), [&](const auto& candidate) {
              return context_key(candidate.function, candidate.entry,
                                 candidate.bindings) == snapshot_key;
            });
        if (target_it == current.end()) {
          changed = true;
          continue;
        }
        auto& target = *target_it;
        const auto old_key = target.exit.canonical_key();
        const auto new_key = evaluated.exit.canonical_key();
        std::string old_observations;
        for (const auto& item : target.observations)
          old_observations += part(observation_identity(item));
        std::string new_observations;
        for (const auto& item : evaluated.observations)
          new_observations += part(observation_identity(item));
        if (old_key != new_key || old_observations != new_observations) {
          target.exit = std::move(evaluated.exit);
          target.observations = std::move(evaluated.observations);
          changed = true;
        }
        changed = changed || contexts_changed;
      }
    }
  }

  InterproceduralLocksetResult result;
  for (auto& function : contexts.by_function) for (auto& context : function.second) {
    const auto key = context_key(context.function, context.entry, context.bindings);
    const auto id = context_id(key);
    result.summaries.push_back({context.function, id, context.entry,
                                context.bindings, context.exit,
                                context.capped || context.entry.precision_degraded() ||
                                    context.exit.precision_degraded()});
    for (auto item : context.observations) {
      item.context_id = id;
      if (context.capped) item.state.degrade_precision();
      result.observations.push_back(std::move(item));
    }
  }
  auto summary_less = [](const auto& a, const auto& b) {
    return std::tie(a.function_id, a.context_id) < std::tie(b.function_id, b.context_id);
  };
  std::sort(result.summaries.begin(), result.summaries.end(), summary_less);
  std::sort(result.observations.begin(), result.observations.end(), [](const auto& a, const auto& b) {
    return std::make_tuple(a.function_id, a.context_id, a.program_point_key,
                           a.object.stable_key(), a.kind, a.location.file,
                           a.location.line, a.location.column) <
           std::make_tuple(b.function_id, b.context_id, b.program_point_key,
                           b.object.stable_key(), b.kind, b.location.file,
                           b.location.line, b.location.column);
  });
  return result;
}

std::string InterproceduralLocksetResult::canonical_key() const {
  std::ostringstream out;
  for (const auto& summary : summaries)
    out << part(summary.function_id) << part(summary.context_id)
        << part(summary.exit_state.canonical_key()) << summary.precision_degraded;
  out << '|';
  for (const auto& item : observations)
    out << part(item.function_id) << part(item.context_id)
        << part(item.program_point_key) << part(item.object.stable_key())
        << static_cast<int>(item.kind) << part(item.location.file)
        << item.location.line << ':' << item.location.column << ';'
        << part(item.state.canonical_key());
  return out.str();
}

}  // namespace ros2sa
