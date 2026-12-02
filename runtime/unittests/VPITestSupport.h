//===- VPITestSupport.h - Compilation-unit test lookup ----------------===//

#ifndef TALOS_RUNTIME_UNITTESTS_VPITESTSUPPORT_H
#define TALOS_RUNTIME_UNITTESTS_VPITESTSUPPORT_H

#include "sv_vpi_user.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Runtime/Runtime.h"

namespace talos::test {

inline vpiHandle findVPINamedMember(vpiHandle owner, PLI_INT32 selector,
                                    std::string_view name) {
  if (!owner)
    return nullptr;
  vpiHandle members = vpi_iterate(selector, owner);
  if (!members)
    return nullptr;
  while (vpiHandle member = vpi_scan(members)) {
    const char *local = vpi_get_str(vpiName, member);
    if (local && local == name) {
      vpi_release_handle(members);
      return member;
    }
    vpi_release_handle(member);
  }
  return nullptr;
}

inline vpiHandle findVPIUnitMember(PLI_INT32 selector, std::string_view name) {
  vpiHandle instances = vpi_iterate(vpiInstance, nullptr);
  if (!instances)
    return nullptr;
  while (vpiHandle unit = vpi_scan(instances)) {
    vpiHandle member = nullptr;
    if (vpi_get(vpiType, unit) == vpiPackage && vpi_get(vpiUnit, unit))
      member = findVPINamedMember(unit, selector, name);
    vpi_release_handle(unit);
    if (member) {
      vpi_release_handle(instances);
      return member;
    }
  }
  return nullptr;
}

// Malformed-image tests need a byte offset in an already validated fixture.
// Unit declarations deliberately have no name-index entry.
inline talos_rt_design_cursor_v1
findVPIUnitImageRecord(const talos_rt_execution_descriptor_v1 &execution,
                       std::string_view local) {
  using namespace reflection;
  const uint8_t *image = execution.design_database;
  HeaderView header(image);
  SemanticDirectoryView directory(image + header.getReserved());
  auto match = [&](uint64_t name) {
    std::string_view text(reinterpret_cast<const char *>(image + name));
    return text.substr(0, compilationUnitPrefix.size()) ==
               compilationUnitPrefix &&
           text.substr(compilationUnitPrefix.size()) == local;
  };
  for (uint64_t i = 0; i != header.getObjectCount(); ++i) {
    uint64_t offset = header.getObjectOffset() + i * ObjectLayout.size;
    if (match(ObjectView(image + offset).getName()))
      return {offset};
  }
  for (uint64_t i = 0; i != directory.getStaticObjectCount(); ++i) {
    uint64_t offset =
        directory.getStaticObjectOffset() + i * StaticObjectLayout.size;
    uint32_t name = StaticObjectView(image + offset).getName();
    if (name && match(header.getStringOffset() + name))
      return {offset};
  }
  return {};
}

} // namespace talos::test

#endif
