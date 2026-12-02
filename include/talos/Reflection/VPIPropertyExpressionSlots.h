//===- VPIPropertyExpressionSlots.h - Compact property slots -----*- C++
//-*-===//

#ifndef TALOS_REFLECTION_VPIPROPERTYEXPRESSIONSLOTS_H
#define TALOS_REFLECTION_VPIPROPERTYEXPRESSIONSLOTS_H

#include "talos/Reflection/VPIObjectModel.h"

#include <array>
#include <cstdint>

namespace talos::reflection {

inline constexpr bool isVPIPropertyStructure(uint32_t kind) {
  return kind == uint32_t(VPIObjectKind::CaseProperty) ||
         kind == uint32_t(VPIObjectKind::CasePropertyItem) ||
         kind == uint32_t(VPIObjectKind::ClockedProp);
}

inline constexpr bool validVPIPropertyStructureArity(uint32_t kind,
                                                     uint32_t count) {
  switch (static_cast<VPIObjectKind>(kind)) {
  case VPIObjectKind::CaseProperty:
    return count >= 2;
  case VPIObjectKind::CasePropertyItem:
    return count >= 1;
  case VPIObjectKind::ClockedProp:
    return count == 2;
  default:
    return false;
  }
}

inline constexpr bool isVPIClockSyntax(uint32_t code) {
  switch (code) {
  case 35: // vpiEventOrOp
  case 39: // vpiPosedgeOp
  case 40: // vpiNegedgeOp
  case 68: // vpiIffOp
    return true;
  default:
    return false;
  }
}

inline constexpr bool vpiClockOperandPermitsEvent(uint32_t code,
                                                  uint64_t ordinal) {
  return code == 35 || (code == 68 && ordinal == 0);
}

struct VPIPropertyOperandRange {
  uint32_t selector = 0;
  uint32_t first = 0;
  uint32_t count = 0;
  bool iterate = false;
};

// IEEE 1800-2023 37.52. Each structure stores a single edge followed by
// either another single edge or a dense group. Case item labels are empty
// for a default arm. All of these slots share the compact operand table.
inline constexpr std::array<VPIPropertyOperandRange, 2>
vpiPropertyOperandRanges(uint32_t kind, uint32_t count) {
  using Kind = VPIObjectKind;
  using Rel = VPIRelationKind;
  if (!validVPIPropertyStructureArity(kind, count))
    return {};
  switch (static_cast<Kind>(kind)) {
  case Kind::CaseProperty:
    return {{{uint32_t(Rel::ConditionRel), 0, 1, false},
             {uint32_t(Kind::CasePropertyItem), 1, count - 1, true}}};
  case Kind::CasePropertyItem:
    return {{{uint32_t(Kind::PropertyExpr), 0, 1, false},
             {uint32_t(Rel::ExprRel), 1, count - 1, true}}};
  case Kind::ClockedProp:
    return {{{uint32_t(Rel::ClockingEventRel), 0, 1, false},
             {uint32_t(Kind::PropertyExpr), 1, 1, false}}};
  default:
    return {};
  }
}

inline constexpr bool isVPIComputedChildRelation(uint32_t kind,
                                                 uint32_t selector) {
  if (!isVPIPropertyStructure(kind))
    return isVPIExpressionChildRelation(selector);
  for (auto range : vpiPropertyOperandRanges(kind, 2))
    if (range.selector == selector)
      return true;
  return false;
}

} // namespace talos::reflection

#endif // TALOS_REFLECTION_VPIPROPERTYEXPRESSIONSLOTS_H
