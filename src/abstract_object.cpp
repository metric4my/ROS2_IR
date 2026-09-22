#include "ros2sa/abstract_object.hpp"

#include <sstream>
#include <utility>

namespace ros2sa {
namespace {
std::string segment_name(const DeclarationIdentity& declaration) {
  const auto position = declaration.qualified_name.rfind("::");
  return position == std::string::npos
             ? declaration.qualified_name
             : declaration.qualified_name.substr(position + 2);
}

void append_part(std::ostringstream& out, const std::string& value) {
  out << value.size() << ':' << value << ';';
}

const char* base_kind_name(BaseObjectKind kind) {
  switch (kind) {
    case BaseObjectKind::instance: return "instance";
    case BaseObjectKind::global_static: return "global_static";
    case BaseObjectKind::allocation_site: return "allocation_site";
    case BaseObjectKind::formal_this: return "formal_this";
    case BaseObjectKind::formal_parameter: return "formal_parameter";
    case BaseObjectKind::unresolved: return "unresolved";
  }
  return "unresolved";
}

AbstractObjectIdentity unresolved_object(const RelativeObjectPath& path) {
  AbstractObjectIdentity result;
  result.base = {BaseObjectKind::unresolved, "", path.display_name(),
                 ObjectResolution::unresolved};
  result.fields = path.fields;
  result.resolution = ObjectResolution::unresolved;
  return result;
}
}  // namespace

const char* to_string(ObjectResolution resolution) {
  switch (resolution) {
    case ObjectResolution::resolved: return "resolved";
    case ObjectResolution::may_alias: return "may_alias";
    case ObjectResolution::unresolved: return "unresolved";
  }
  return "unresolved";
}

bool DeclarationIdentity::operator==(const DeclarationIdentity& other) const {
  return declaration_usr == other.declaration_usr &&
         qualified_name == other.qualified_name;
}

bool BaseObjectIdentity::operator==(const BaseObjectIdentity& other) const {
  return kind == other.kind && symbol_id == other.symbol_id &&
         display_name == other.display_name && resolution == other.resolution;
}

bool AbstractObjectIdentity::operator==(const AbstractObjectIdentity& other) const {
  return base == other.base && fields == other.fields &&
         resolution == other.resolution && alias_class == other.alias_class;
}

std::string AbstractObjectIdentity::stable_key() const {
  std::ostringstream out;
  append_part(out, base_kind_name(base.kind));
  append_part(out, base.symbol_id);
  append_part(out, to_string(resolution));
  append_part(out, alias_class);
  for (const auto& field : fields) append_part(out, field.declaration_usr);
  return out.str();
}

std::string AbstractObjectIdentity::display_name() const {
  std::string value = base.display_name;
  for (const auto& field : fields) {
    if (!value.empty()) value += '.';
    value += segment_name(field);
  }
  return value;
}

FormalObjectBase FormalObjectBase::this_object() {
  FormalObjectBase result;
  result.kind = FormalBaseKind::this_object;
  return result;
}

FormalObjectBase FormalObjectBase::parameter(std::size_t index) {
  FormalObjectBase result;
  result.kind = FormalBaseKind::parameter;
  result.parameter_index = index;
  return result;
}

FormalObjectBase FormalObjectBase::concrete(BaseObjectIdentity base) {
  FormalObjectBase result;
  result.kind = FormalBaseKind::concrete;
  result.concrete_base = std::move(base);
  return result;
}

FormalObjectBase FormalObjectBase::unresolved() { return {}; }

std::string RelativeObjectPath::display_name() const {
  std::string value;
  switch (base.kind) {
    case FormalBaseKind::this_object:
      value = "this";
      break;
    case FormalBaseKind::parameter:
      value = "param" + std::to_string(base.parameter_index);
      break;
    case FormalBaseKind::concrete:
      value = base.concrete_base.display_name;
      break;
    case FormalBaseKind::unresolved:
      value = "unresolved";
      break;
  }
  for (const auto& field : fields) {
    if (!value.empty()) value += '.';
    value += segment_name(field);
  }
  return value;
}

AbstractObjectIdentity bind_object_path(
    const RelativeObjectPath& path,
    const ObjectBindingEnvironment& bindings) {
  AbstractObjectIdentity result;
  switch (path.base.kind) {
    case FormalBaseKind::this_object:
      if (!bindings.receiver) return unresolved_object(path);
      result = *bindings.receiver;
      break;
    case FormalBaseKind::parameter: {
      const auto found = bindings.parameters.find(path.base.parameter_index);
      if (found == bindings.parameters.end()) return unresolved_object(path);
      result = found->second;
      break;
    }
    case FormalBaseKind::concrete:
      result.base = path.base.concrete_base;
      result.resolution = path.base.concrete_base.resolution;
      break;
    case FormalBaseKind::unresolved:
      return unresolved_object(path);
  }
  result.fields.insert(result.fields.end(), path.fields.begin(), path.fields.end());
  if (result.base.resolution == ObjectResolution::unresolved)
    result.resolution = ObjectResolution::unresolved;
  else if (result.base.resolution == ObjectResolution::may_alias ||
           result.resolution == ObjectResolution::may_alias)
    result.resolution = ObjectResolution::may_alias;
  else
    result.resolution = ObjectResolution::resolved;
  return result;
}

}  // namespace ros2sa
