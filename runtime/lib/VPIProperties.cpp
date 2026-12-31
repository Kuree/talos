//===- VPIProperties.cpp - Type info, properties and name lookup ----------===//
//
// Type info, value shapes/sources, properties, names, hierarchical lookup,
// and vpi_get/vpi_get64.
//
//===----------------------------------------------------------------------===//

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "VPIShared.h"

#include "ProcessShared.h"
#include "VPIHandleToken.h"

using namespace talos::runtime::vpi;

bool vpi::infoFor(__vpiHandle *handle, talos_rt_design_info_v1 &info) {
  if (!handle->hasInfo) {
    talos_rt_status status = talos_rt_cached_design_info(
        handle->owner->context, handle->cursor, &handle->info);
    if (status != TALOS_RT_OK) {
      setError(handle->owner, "design metadata lookup failed");
      return false;
    }
    handle->hasInfo = true;
  }
  info = handle->info;
  return true;
}

namespace {

enum class VPIValueShape { Neither, Scalar, Vector };

bool valueShapeFor(__vpiHandle *handle,
                   const talos_rt_design_info_v1 &objectInfo,
                   VPIValueShape &shape) {
  if (handle->form == VPIObjectForm::SnapshotValue) {
    if (handle->snapshot->bitSelection) {
      shape = VPIValueShape::Scalar;
      return true;
    }
    talos_rt_design_semantic_type_info_v1 semantic{};
    if (handle->snapshot->integral &&
        semanticTypeInfo(handle, handle->snapshot->semantic, semantic) &&
        ((semantic.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0 ||
         semantic.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
         semantic.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
         semantic.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION)) {
      shape = VPIValueShape::Vector;
      return true;
    }
    shape = !handle->snapshot->integral ? VPIValueShape::Neither
            : objectInfo.bit_width == 1 ? VPIValueShape::Scalar
                                        : VPIValueShape::Vector;
    return true;
  }
  talos_rt_design_cursor_v1 cursor{objectInfo.type_offset};
  for (;;) {
    talos_rt_design_type_info_v1 type{};
    if (cursor.offset == 0 ||
        talos_rt_cached_design_type_info(handle->owner->context, cursor,
                                         &type) != TALOS_RT_OK) {
      setError(handle->owner, "design type metadata lookup failed",
               vpiInternal);
      return false;
    }

    const bool packed = (type.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0;
    if (type.kind == TALOS_RT_DESIGN_TYPE_ARRAY && !packed) {
      cursor = type.element_type;
      continue;
    }
    if (type.kind == TALOS_RT_DESIGN_TYPE_SCALAR) {
      // Non-packed scalar metadata represents real-valued objects. They are
      // neither scalar nor vector in the VPI net/variable diagrams.
      shape = !packed               ? VPIValueShape::Neither
              : type.bit_width == 1 ? VPIValueShape::Scalar
                                    : VPIValueShape::Vector;
      return true;
    }
    if (packed && (type.kind == TALOS_RT_DESIGN_TYPE_ARRAY ||
                   type.kind == TALOS_RT_DESIGN_TYPE_STRUCT ||
                   type.kind == TALOS_RT_DESIGN_TYPE_UNION)) {
      // Packed aggregates are vectors even when their flattened width is one.
      shape = VPIValueShape::Vector;
      return true;
    }
    shape = VPIValueShape::Neither;
    return true;
  }
}

bool hasValueRequirement(
    const talos::reflection::VPIValuePolicyDescriptor &policy,
    talos::reflection::VPIValueRequirement requirement) {
  return (policy.requirements & static_cast<uint8_t>(requirement)) != 0;
}

// The storage of a ref obj: that of its vpiActual or, for an element or a
// member of an aggregate, which the design has no such object for, that of the
// port it is the vpiLowConn of.
struct VPIRefActualValueSource {
  talos_rt_design_cursor_v1 cursor{};
  uint32_t exactType = 0;
  talos_rt_design_info_v1 info{};
};

bool refActualValueSource(__vpiHandle *handle,
                          VPIRefActualValueSource &source) {
  if (handle->form != VPIObjectForm::Design ||
      handle->exactVpiType != vpiRefObj) {
    setError(handle->owner, "invalid VPI RefObj actual source", vpiInternal);
    return false;
  }
  VPIRelationRange range{};
  bool statement = false;
  talos_rt_status status = talos_rt_cached_vpi_relation_range(
      handle->owner->context, handle->cursor, vpiActual, false, &range);
  if (status == TALOS_RT_EOF) {
    talos_rt_design_cursor_v1 semantic{};
    const talos::reflection::VPIIndexedTypeResultDescriptor *element = nullptr;
    if (talos_rt_cached_vpi_relation_range(handle->owner->context,
                                           handle->cursor, vpiPort, true,
                                           &range) == TALOS_RT_OK &&
        range.count == 1 &&
        talos_rt_cached_vpi_relation_target(handle->owner->context, range.first,
                                            &source.cursor, &source.exactType,
                                            &statement) == TALOS_RT_OK &&
        !statement &&
        talos_rt_cached_design_info(handle->owner->context, source.cursor,
                                    &source.info) == TALOS_RT_OK &&
        talos_rt_cached_design_semantic_root(
            handle->owner->context, source.cursor, &semantic) == TALOS_RT_OK)
      element = talos::reflection::findVPIIndexedTypeResult(
          talos::reflection::VPIIndexedAccessKind::VariableElement,
          semanticTypespecKind(handle->owner, semantic));
    if (element) {
      source.exactType = element->resultType;
      return true;
    }
  }
  if (status != TALOS_RT_OK || range.count != 1 ||
      talos_rt_cached_vpi_relation_target(handle->owner->context, range.first,
                                          &source.cursor, &source.exactType,
                                          &statement) != TALOS_RT_OK ||
      statement ||
      talos_rt_cached_design_info(handle->owner->context, source.cursor,
                                  &source.info) != TALOS_RT_OK) {
    setError(handle->owner, "VPI RefObj actual cannot be resolved",
             vpiInternal);
    return false;
  }
  return true;
}

// An unresolved lexical declaration has an original default graph, but no
// elaborated value or type. Do not turn absent metadata into a zero value.
bool unresolvedValueParameter(uint32_t type,
                              const talos_rt_design_info_v1 &info) {
  return type == vpiParameter &&
         (info.capabilities & TALOS_RT_DESIGN_CAP_UNRESOLVED_VALUE_PARAMETER) !=
             0;
}

bool isSourceClassProperty(const talos_rt_design_info_v1 &info) {
  return info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
         (info.capabilities & TALOS_RT_DESIGN_CAP_SOURCE_CLASS_PROPERTY) != 0;
}

const char *unavailableVariableValue(const talos_rt_design_info_v1 &info) {
  if (isAssertionLocal(info))
    return "assertion local declaration has no accessible value";
  if (isSourceClassProperty(info))
    return "lexical generic class property has no elaborated value";
  return nullptr;
}

} // namespace

bool vpi::rejectUnavailableVariableValue(__vpiHandle *handle) {
  if (handle->form != VPIObjectForm::Design)
    return false;
  talos_rt_design_info_v1 info{};
  if (!infoFor(handle, info))
    return false;
  if (const char *message = unavailableVariableValue(info)) {
    setError(handle->owner, message, vpiNotice);
    return true;
  }
  return false;
}

bool vpi::isUnstoredVariable(VPIState *state,
                             talos_rt_design_cursor_v1 cursor) {
  talos_rt_design_info_v1 info{};
  return talos_rt_cached_design_info(state->context, cursor, &info) ==
             TALOS_RT_OK &&
         info.kind == TALOS_RT_DESIGN_RECORD_STORAGE &&
         (info.capabilities & TALOS_RT_DESIGN_CAP_UNSTORED_VARIABLE) != 0;
}

void vpi::setReadError(VPIState *state, talos_rt_design_cursor_v1 cursor,
                       const char *message) {
  if (isUnstoredVariable(state, cursor))
    setError(state,
             "the value of an argument or return variable of this function or "
             "task is not available",
             vpiNotice);
  else
    setError(state, message);
}

bool vpi::isUnresolvedTypeAlias(__vpiHandle *handle) {
  if (handle->form != VPIObjectForm::Design)
    return false;
  talos_rt_design_info_v1 info{};
  return infoFor(handle, info) &&
         (info.capabilities & TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_ALIAS) != 0;
}

uint32_t vpi::sourceInheritanceCapabilities(__vpiHandle *handle) {
  if (handle->form != VPIObjectForm::Design || handle->statement)
    return 0;
  talos_rt_design_info_v1 info{};
  return infoFor(handle, info) &&
                 info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT
             ? info.capabilities
             : 0;
}

bool vpi::rejectUnavailableInheritanceRelation(__vpiHandle *handle,
                                               uint32_t selector,
                                               bool iterate) {
  uint32_t caps = sourceInheritanceCapabilities(handle);
  const char *message = nullptr;
  if (!iterate && selector == vpiClassTypespec &&
      (caps & TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_BASE))
    message = "lexical base type requires an unsupported source form";
  else if (iterate && selector == vpiArgument &&
           (caps & TALOS_RT_DESIGN_CAP_UNAVAILABLE_CONSTRUCTOR_ARGUMENTS))
    message = "constructor argument source expressions are unavailable";
  else if (iterate && selector == vpiParamAssign &&
           (caps & TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_PARAMETERS))
    message = "explicit class parameter source assignments are unavailable";
  else if (!iterate && selector == vpiRhs &&
           (caps & TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_PARAMETER_RHS))
    message = "explicit parameter source expression or type is unavailable";
  else if (iterate && (caps & TALOS_RT_DESIGN_CAP_LEXICAL_CLASS_TYPESPEC) &&
           (selector == vpiVariables || selector == vpiMethods ||
            selector == vpiConstraint || selector == vpiNamedEvent ||
            selector == vpiNamedEventArray || selector == vpiTypedef ||
            selector == vpiInternalScope))
    message =
        "lexical class type does not provide this specialization inventory";
  auto targetFor = [&](talos_rt_design_cursor_v1 source, uint32_t relation,
                       talos_rt_design_cursor_v1 &target) {
    VPIRelationRange range{};
    uint32_t kind = 0;
    bool statement = false;
    return talos_rt_cached_vpi_relation_range(handle->owner->context, source,
                                              relation, false,
                                              &range) == TALOS_RT_OK &&
           range.count == 1 &&
           talos_rt_cached_vpi_relation_target(handle->owner->context,
                                               range.first, &target, &kind,
                                               &statement) == TALOS_RT_OK &&
           !statement;
  };
  if (!iterate && selector == vpiRhs &&
      (caps & TALOS_RT_DESIGN_CAP_DEFAULT_CLASS_PARAMETER_ASSIGNMENT)) {
    talos_rt_design_cursor_v1 parameter{};
    talos_rt_design_info_v1 info{};
    if (targetFor(handle->cursor, vpiLhs, parameter) &&
        talos_rt_cached_design_info(handle->owner->context, parameter, &info) ==
            TALOS_RT_OK &&
        (info.capabilities & TALOS_RT_DESIGN_CAP_UNAVAILABLE_PARAMETER_DEFAULT))
      message = "original parameter default form is unavailable";
  }
  if (!iterate && selector == vpiExtends &&
      (caps & TALOS_RT_DESIGN_CAP_LEXICAL_CLASS_TYPESPEC)) {
    talos_rt_design_cursor_v1 definition{}, clause{};
    talos_rt_design_info_v1 info{};
    if (targetFor(handle->cursor, vpiClassDefn, definition) &&
        targetFor(definition, vpiExtends, clause) &&
        talos_rt_cached_design_info(handle->owner->context, clause, &info) ==
            TALOS_RT_OK &&
        (info.capabilities & TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_BASE))
      message = "lexical base type requires an unsupported source form";
  }
  if (!message)
    return false;
  setError(handle->owner, message, vpiNotice);
  return true;
}

bool vpi::rejectUnresolvedParameterQuery(__vpiHandle *handle) {
  if (handle->form != VPIObjectForm::Design)
    return false;
  const uint32_t type = static_cast<uint32_t>(vpiTypeForHandle(handle));
  talos_rt_design_info_v1 info{};
  bool unresolved = false;
  if (type == vpiParameter && infoFor(handle, info))
    unresolved = unresolvedValueParameter(type, info);
  if (unresolved)
    setError(handle->owner,
             "lexical generic parameter has no elaborated value or type",
             vpiNotice);
  return unresolved;
}

bool vpi::valueSourceFor(
    __vpiHandle *handle,
    const talos::reflection::VPIValuePolicyDescriptor &queryPolicy,
    VPIValueSource &source) {
  if (handle->form == VPIObjectForm::ContAssignBit) {
    setError(handle->owner, "assignment bit has no retained contribution value",
             vpiNotice);
    return false;
  }
  source = {};
  source.form = handle->form;
  source.cursor = handle->cursor;
  source.selectionBitOffset = handle->selectionBitOffset;
  source.exactType = static_cast<uint32_t>(vpiTypeForHandle(handle));
  source.policy = &queryPolicy;
  if (handle->form == VPIObjectForm::IntegralConstant) {
    source.info.kind = TALOS_RT_DESIGN_RECORD_STATIC_OBJECT;
    source.info.bit_width = 64;
  } else if (!infoFor(handle, source.info)) {
    return false;
  }

  if (source.exactType == vpiPrimTerm || source.exactType == vpiGate ||
      source.exactType == vpiUdp || source.exactType == vpiSwitch)
    return preparePrimitiveValue(handle, source);

  if (queryPolicy.readSemantics ==
      talos::reflection::VPIValueReadSemantics::EvaluateActual) {
    VPIRefActualValueSource actual{};
    if (!refActualValueSource(handle, actual))
      return false;
    source.form = VPIObjectForm::Design;
    source.cursor = actual.cursor;
    source.info = actual.info;
    source.exactType = actual.exactType;
    source.selectionBitOffset = 0;
    source.policy = talos::reflection::findVPIValuePolicy(source.exactType);
    if (!source.policy) {
      setError(handle->owner,
               "vpi_get_value is not defined for the VPI RefObj actual",
               vpiNotice);
      return false;
    }
    source.hasSemanticCursor = talos_rt_cached_design_semantic_root(
                                   handle->owner->context, source.cursor,
                                   &source.semanticCursor) == TALOS_RT_OK;
  } else {
    source.hasSemanticCursor = semanticCursorFor(handle, source.semanticCursor);
  }
  if (const char *message = unavailableVariableValue(source.info)) {
    setError(handle->owner, message, vpiNotice);
    return false;
  }
  if (unresolvedValueParameter(source.exactType, source.info)) {
    setError(handle->owner,
             "lexical generic parameter has no elaborated value or type",
             vpiNotice);
    return false;
  }
  if (source.exactType == vpiEnumConst && source.info.bit_width == 0) {
    setError(handle->owner, "enum constant has no retained typed value",
             vpiNotice);
    return false;
  }
  if (source.exactType == vpiOperation && !source.hasSemanticCursor) {
    VPIExpressionInfo expression{};
    source.zeroReplication =
        source.form == VPIObjectForm::Design &&
        talos_rt_cached_vpi_expression(handle->owner->context, source.cursor,
                                       &expression) == TALOS_RT_OK &&
        talos::reflection::isVPIZeroReplication(
            expression.kind, expression.code, expression.sourceFlags);
    if (source.zeroReplication)
      return true;
    setError(handle->owner, "original expression has no elaborated result type",
             vpiNotice);
    return false;
  }
  return true;
}

bool vpi::valueRequirementsSatisfied(
    __vpiHandle *handle, const VPIValueSource &source,
    const talos::reflection::VPIValuePolicyDescriptor &policy) {
  const auto &objectInfo = source.info;
  if (source.primitiveValue)
    return true;
  using Requirement = talos::reflection::VPIValueRequirement;
  if (handle->form == VPIObjectForm::IntegralConstant ||
      handle->form == VPIObjectForm::SnapshotValue)
    return true;
  VPIClassMemberBinding member{};
  if (talos_rt_cached_vpi_class_member(handle->owner->context, handle->cursor,
                                       &member) == TALOS_RT_OK &&
      !member.isStatic && !handle->dynamicObject) {
    setError(handle->owner,
             "a non-static class member requires a live class object",
             vpiNotice);
    return false;
  }
  VPIFrozenValue frozen{};
  if (handle->form == VPIObjectForm::Design &&
      talos_rt_cached_vpi_frozen_value(handle->owner->context, handle->cursor,
                                       &frozen) == TALOS_RT_OK)
    return true;
  VPIExpressionInfo expression{};
  if (handle->form == VPIObjectForm::Design &&
      talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                     &expression) == TALOS_RT_OK)
    return true;
  talos_rt_design_type_info_v1 type{};
  if (objectInfo.type_offset == 0 ||
      talos_rt_cached_design_type_info(handle->owner->context,
                                       {objectInfo.type_offset},
                                       &type) != TALOS_RT_OK) {
    setError(handle->owner, "design type metadata lookup failed", vpiInternal);
    return false;
  }
  // Compiler-emitted databases predating semantic-kind preservation label
  // storage/net records generically as vpiReg/vpiNet; they must not thereby
  // make a whole unpacked aggregate readable.
  if (isWholeUnpackedAggregate(type)) {
    setError(handle->owner,
             "vpi_get_value is not defined for a whole unpacked aggregate",
             vpiNotice);
    return false;
  }
  if (hasValueRequirement(policy, Requirement::RejectClassDefinitionOrigin)) {
    if (handle->classDefinitionOrigin) {
      setError(handle->owner,
               "vpi_get_value is not defined for a variable or event handle "
               "obtained from a class definition",
               vpiNotice);
      return false;
    }
  }
  return true;
}

bool vpi::resolveObjectTypeValueFormat(__vpiHandle *handle,
                                       const VPIValueSource &source,
                                       PLI_INT32 &format) {
  if (source.zeroReplication) {
    format = vpiVectorVal;
    return true;
  }
  if (source.primitiveValue) {
    format = vpiScalarVal;
    return true;
  }
  using Default = talos::reflection::VPIValueDefaultFormat;
  switch (source.policy->defaultFormat) {
  case Default::Integer:
    format = vpiIntVal;
    return true;
  case Default::Real:
    format = vpiRealVal;
    return true;
  case Default::String:
    format = vpiStringVal;
    return true;
  case Default::Time:
    format = vpiTimeVal;
    return true;
  case Default::ScalarOrVector: {
    if (source.exactType == vpiNetBit || source.exactType == vpiRegBit) {
      format = vpiScalarVal;
      return true;
    }
    VPIValueShape shape = VPIValueShape::Neither;
    if (!valueShapeFor(handle, source.info, shape))
      return false;
    if (shape == VPIValueShape::Scalar)
      format = vpiScalarVal;
    else if (shape == VPIValueShape::Vector)
      format = vpiVectorVal;
    else {
      setError(handle->owner, "VPI object has no scalar or vector value shape",
               vpiInternal);
      return false;
    }
    return true;
  }
  case Default::Semantic: {
    if (source.exactType == vpiPartSelect ||
        source.exactType == vpiIndexedPartSelect) {
      format = vpiVectorVal;
      return true;
    }
    if (!source.hasSemanticCursor) {
      // Integral constants synthesized by traversal do not carry a semantic
      // type record; their closest representation is an integer.
      if (handle->form == VPIObjectForm::IntegralConstant) {
        format = vpiIntVal;
        return true;
      }
      setError(handle->owner, "VPI semantic value format is unavailable",
               vpiInternal);
      return false;
    }
    talos_rt_design_semantic_type_info_v1 semantic{};
    if (!semanticTypeInfo(handle, source.semanticCursor, semantic))
      return false;
    switch (semantic.kind) {
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL:
    case TALOS_RT_DESIGN_SEMANTIC_REAL:
    case TALOS_RT_DESIGN_SEMANTIC_REALTIME:
      format = vpiRealVal;
      return true;
    case TALOS_RT_DESIGN_SEMANTIC_STRING:
      format = vpiStringVal;
      return true;
    case TALOS_RT_DESIGN_SEMANTIC_TIME:
      format = vpiTimeVal;
      return true;
    case TALOS_RT_DESIGN_SEMANTIC_BYTE:
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
    case TALOS_RT_DESIGN_SEMANTIC_INT:
    case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
    case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
      format = vpiIntVal;
      return true;
    default:
      break;
    }
    if (source.exactType == vpiAttribute) {
      format = source.info.bit_width == 1 ? vpiScalarVal : vpiVectorVal;
      return true;
    }
    VPIValueShape shape = VPIValueShape::Neither;
    if (!valueShapeFor(handle, source.info, shape))
      return false;
    if (shape == VPIValueShape::Scalar) {
      format = vpiScalarVal;
      return true;
    }
    if (shape == VPIValueShape::Vector) {
      format = vpiVectorVal;
      return true;
    }
    setError(handle->owner, "VPI semantic object has no value representation",
             vpiInternal);
    return false;
  }
  }
  setError(handle->owner, "unknown generated VPI value default", vpiInternal);
  return false;
}

namespace {

int vpiTypeFor(uint32_t kind) {
  switch (kind) {
  case TALOS_RT_DESIGN_RECORD_SCOPE:
    return vpiModule;
  case TALOS_RT_DESIGN_RECORD_STORAGE:
    return vpiReg;
  case TALOS_RT_DESIGN_RECORD_NET:
    return vpiNet;
  case TALOS_RT_DESIGN_RECORD_FUNCTION:
    return vpiFunction;
  case TALOS_RT_DESIGN_RECORD_PORT:
    return vpiPort;
  default:
    return vpiUndefined;
  }
}

} // namespace

PLI_INT32 vpi::vpiTypeForHandle(VPIHandleKind kind) {
  switch (kind) {
  case VPIHandleKind::Iterator:
    return vpiIterator;
  case VPIHandleKind::Callback:
    return vpiCallback;
  case VPIHandleKind::ScheduledEvent:
    return vpiSchedEvent;
  case VPIHandleKind::SystemTf:
    return vpiUserSystf;
  case VPIHandleKind::InterModPath:
    return vpiInterModPath;
  case VPIHandleKind::TimeQueue:
    return vpiTimeQueue;
  case VPIHandleKind::Object:
    return vpiUndefined;
  }
  return vpiUndefined;
}

PLI_INT32 vpi::vpiTypeForHandle(__vpiHandle *handle) {
  if (!handle)
    return vpiUndefined;
  if (handle->kind != VPIHandleKind::Object)
    return vpiTypeForHandle(handle->kind);
  if (handle->exactVpiType != 0)
    return static_cast<PLI_INT32>(handle->exactVpiType);
  uint32_t exact = 0;
  if (talos_rt_cached_vpi_type(handle->owner->context, handle->cursor,
                               &exact) == TALOS_RT_OK &&
      exact != 0) {
    handle->exactVpiType = exact;
    return static_cast<PLI_INT32>(exact);
  }
  talos_rt_design_info_v1 info{};
  return infoFor(handle, info) ? vpiTypeFor(info.kind) : vpiUndefined;
}

const talos::reflection::VPIPropertyDescriptor *
vpi::propertyFor(__vpiHandle *handle, PLI_INT32 property) {
  PLI_INT32 type = vpiTypeForHandle(handle);
  if (type == vpiUndefined)
    return nullptr;
  const auto *descriptor = talos::reflection::findVPIProperty(
      static_cast<uint32_t>(type), static_cast<uint32_t>(property));
  if (!descriptor) {
    setError(handle->owner,
             handle->protectedObject
                 ? "property access is denied for a protected VPI object"
                 : "property is not defined for this VPI object",
             handle->protectedObject ? vpiError : vpiNotice);
  } else if (handle->protectedObject &&
             descriptor->protectedAccess ==
                 talos::reflection::VPIPropertyProtectedAccess::Denied) {
    setError(handle->owner,
             "property access is denied for a protected VPI object", vpiError);
    return nullptr;
  }
  return descriptor;
}

// Optional immutable facts are sparse overrides, not default values. Legacy
// images and live views without a row retain the generated derived behavior.
talos_rt_status vpi::optionalPropertyFor(
    __vpiHandle *handle,
    const talos::reflection::VPIPropertyDescriptor *descriptor,
    VPIFixedPropertyValue &value) {
  if (!descriptor || handle->form != VPIObjectForm::Design ||
      descriptor->realization !=
          talos::reflection::VPIPropertyRealization::OptionalImage)
    return TALOS_RT_EOF;
  auto status = talos_rt_cached_vpi_fixed_property(
      handle->owner->context, handle->cursor, descriptor->property, &value);
  if (status == TALOS_RT_OK &&
      value.kind != static_cast<uint8_t>(descriptor->valueKind))
    status = TALOS_RT_INVALID_DESIGN;
  if (status == TALOS_RT_EOF) {
    talos_rt_design_info_v1 info{};
    if (infoFor(handle, info) && isSourceClassProperty(info)) {
      setError(handle->owner, "lexical class property modifier is unavailable",
               vpiNotice);
      return TALOS_RT_INVALID_ARGUMENT;
    }
  }
  if (status != TALOS_RT_OK && status != TALOS_RT_EOF)
    setError(handle->owner, "optional VPI property image lookup failed",
             vpiInternal);
  return status;
}

bool vpi::fixedPropertyFor(
    __vpiHandle *handle,
    const talos::reflection::VPIPropertyDescriptor &descriptor,
    VPIFixedPropertyValue &value) {
  talos_rt_status status = talos_rt_cached_vpi_fixed_property(
      handle->owner->context, handle->cursor, descriptor.property, &value);
  if (status == TALOS_RT_OK) {
    // IEEE 1800-2023 37.16: the declaration is vpiNettypeNet, while every
    // selected part of that declaration is vpiNettypeNetSelect. The immutable
    // image stores the declaration fact once; selection provenance belongs to
    // this cold query handle and must not be pushed into simulation state.
    if (descriptor.property == vpiNetType &&
        handle->form == VPIObjectForm::Indexed &&
        value.payload == static_cast<uint64_t>(vpiNettypeNet))
      value.payload = static_cast<uint64_t>(vpiNettypeNetSelect);
    return true;
  }
  if (status == TALOS_RT_EOF &&
      (descriptor.valueKind ==
           talos::reflection::VPIPropertyValueKind::Boolean ||
       descriptor.property == vpiDefFile ||
       descriptor.property == vpiDefLineNo)) {
    value = {};
    value.kind = static_cast<uint8_t>(descriptor.valueKind);
    if (descriptor.property == vpiIsProtected)
      value.payload = handle->protectedObject;
    return true;
  }
  setError(handle->owner,
           status == TALOS_RT_EOF ? "fixed VPI property value is unavailable"
                                  : "fixed VPI property image lookup failed",
           status == TALOS_RT_EOF ? vpiNotice : vpiInternal);
  return false;
}

bool vpi::indexedImagePropertyFor(
    __vpiHandle *handle,
    const talos::reflection::VPIPropertyDescriptor &descriptor,
    uint32_t &value) {
  if (descriptor.property != vpiResolvedNetType) {
    setError(handle->owner, "unsupported indexed-image VPI property",
             vpiInternal);
    return false;
  }
  talos_rt_design_info_v1 info{};
  if (!infoFor(handle, info))
    return false;
  uint64_t bitOffset =
      handle->form == VPIObjectForm::Indexed ? handle->selectionBitOffset : 0;
  talos_rt_status status = talos_rt_cached_vpi_resolved_net_type(
      handle->owner->context, handle->cursor, bitOffset, info.bit_width,
      &value);
  if (status == TALOS_RT_OK)
    return true;
  setError(handle->owner,
           status == TALOS_RT_EOF ? "indexed VPI property value is unavailable"
                                  : "indexed VPI property image lookup failed",
           status == TALOS_RT_EOF ? vpiNotice : vpiInternal);
  return false;
}

namespace {

int exactTypeFor(VPIState *state, talos_rt_design_cursor_v1 cursor,
                 uint32_t fallbackKind) {
  uint32_t exact = 0;
  if (talos_rt_cached_vpi_type(state->context, cursor, &exact) == TALOS_RT_OK)
    return static_cast<int>(exact);
  return vpiTypeFor(fallbackKind);
}

} // namespace

bool vpi::nameFor(__vpiHandle *handle, std::string &name, bool localMember) {
  const uint8_t *data = nullptr;
  uint64_t size = 0;
  talos_rt_status status = talos_rt_cached_design_name(
      handle->owner->context, handle->cursor, &data, &size);
  if (localMember) {
    VPIClassMemberBinding member{};
    if (talos_rt_cached_vpi_class_member(handle->owner->context, handle->cursor,
                                         &member) == TALOS_RT_OK) {
      data = member.name;
      size = member.nameSize;
      status = TALOS_RT_OK;
    }
  }
  if (status != TALOS_RT_OK) {
    setError(handle->owner, "design name lookup failed");
    return false;
  }
  TALOS_RT_TRY {
    if (size == 0)
      name.clear();
    else
      name.assign(reinterpret_cast<const char *>(data),
                  static_cast<size_t>(size));
    if (handle->form == VPIObjectForm::Indexed)
      for (const VPISelectionStep &step : handle->selectionSteps) {
        if (step.memberSelection) {
          talos_rt_design_semantic_type_edge_v1 edge{};
          if (!semanticEdge(handle, step.memberSemanticParent,
                            step.selectionOrdinal, edge) ||
              edge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER ||
              edge.name_size == 0)
            return false;
          name.push_back('.');
          name.append(reinterpret_cast<const char *>(edge.name),
                      static_cast<size_t>(edge.name_size));
        } else {
          name.push_back('[');
          if (step.associativeKey) {
            std::string key;
            if (!decompileSnapshot(handle, *step.associativeKey->expression,
                                   key))
              return false;
            name += key;
          } else {
            name += std::to_string(step.index);
          }
          name.push_back(']');
        }
      }
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not materialize design name", vpiSystem);
    return false;
  }
}

std::optional<VPIObjectTimeScale> vpi::timeScopeFor(__vpiHandle *handle) {
  if (!handle || handle->kind != VPIHandleKind::Object)
    return std::nullopt;
  auto *context = handle->owner->context;
  talos_rt_design_cursor_v1 cursor = handle->cursor;
  bool statement = handle->statement;
  std::vector<uint64_t> lexicalParents;
  for (;;) {
    talos_rt_design_cursor_v1 parent{};
    bool parentIsStatement = false;
    talos_rt_status status;
    if (statement) {
      status = talos_rt_cached_vpi_statement_enclosing_scope(
          context, cursor, &parent, &parentIsStatement);
    } else {
      talos_rt_design_info_v1 info{};
      if (talos_rt_cached_design_info(context, cursor, &info) != TALOS_RT_OK)
        return std::nullopt;
      if (info.kind == TALOS_RT_DESIGN_RECORD_SCOPE) {
        if (auto *scope = talos_rt_find_dpi_scope(context, info.handle.id))
          return VPIObjectTimeScale{scope->timeUnit, scope->timePrecision};
        return std::nullopt;
      }
      if (info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
          exactTypeFor(handle->owner, cursor, info.kind) == vpiPackage) {
        VPIFixedPropertyValue unit{}, precision{};
        if (talos_rt_cached_vpi_fixed_property(context, cursor, vpiTimeUnit,
                                               &unit) == TALOS_RT_OK &&
            talos_rt_cached_vpi_fixed_property(
                context, cursor, vpiTimePrecision, &precision) == TALOS_RT_OK)
          return VPIObjectTimeScale{static_cast<int32_t>(unit.payload),
                                    static_cast<int32_t>(precision.payload)};
      }
      // A procedure or variable in a package has a lexical vpiScope whose
      // time scale is independent of the physical owner used for storage.
      VPIRelationRange range{};
      if (talos_rt_cached_vpi_relation_range(context, cursor, vpiScope, false,
                                             &range) == TALOS_RT_OK &&
          range.count == 1) {
        uint32_t kind = 0;
        status = talos_rt_cached_vpi_relation_target(
            context, range.first, &parent, &kind, &parentIsStatement);
        if (std::find(lexicalParents.begin(), lexicalParents.end(),
                      parent.offset) != lexicalParents.end())
          return std::nullopt;
        TALOS_RT_TRY { lexicalParents.push_back(parent.offset); }
        TALOS_RT_CATCH_ALL { return std::nullopt; }
      } else {
        status = talos_rt_cached_design_parent(context, cursor, &parent);
      }
    }
    if (status != TALOS_RT_OK || parent.offset == cursor.offset)
      return std::nullopt;
    cursor = parent;
    statement = parentIsStatement;
  }
}

namespace {

struct StatementNameComponent {
  talos_rt_design_cursor_v1 cursor;
  std::string_view name;
};

bool collectStatementName(const talos_rt_context *context,
                          talos_rt_design_cursor_v1 &cursor, uint64_t stop,
                          std::vector<StatementNameComponent> &components) {
  while (cursor.offset != stop) {
    const uint8_t *data = nullptr;
    uint64_t size = 0;
    if (talos_rt_cached_design_name(context, cursor, &data, &size) !=
        TALOS_RT_OK)
      return false;
    if (size) {
      // The cached name length comes from std::string_view::size().
      components.push_back(
          {cursor, {reinterpret_cast<const char *>(data),
                    static_cast<size_t>(size)}});
    } else {
      bool scope = false;
      if (talos_rt_cached_vpi_statement_is_scope(context, cursor, &scope) !=
              TALOS_RT_OK ||
          scope)
        return false;
    }
    // A named assertion is a hierarchy component even though its action
    // uses the nearest enclosing lexical scope (IEEE 1800-2023 23.6).
    talos_rt_design_cursor_v1 parent{};
    auto status =
        talos_rt_cached_vpi_statement_parent(context, cursor, &parent);
    if (status == TALOS_RT_EOF)
      return stop == 0;
    if (status != TALOS_RT_OK)
      return false;
    cursor = parent;
  }
  return true;
}

} // namespace

bool vpi::fullNameForStatement(__vpiHandle *handle, std::string &name) {
  TALOS_RT_TRY {
    auto *context = handle->owner->context;
    std::vector<StatementNameComponent> components;
    talos_rt_design_cursor_v1 cursor = handle->cursor;
    if (!collectStatementName(context, cursor, 0, components))
      return false;
    bool statement = false;
    if (talos_rt_cached_vpi_statement_enclosing_scope(
            context, cursor, &cursor, &statement) != TALOS_RT_OK ||
        statement)
      return false;
    const uint8_t *baseName = nullptr;
    uint64_t baseNameSize = 0;
    uint32_t baseType = 0;
    if (talos_rt_cached_design_name(context, cursor, &baseName,
                                    &baseNameSize) != TALOS_RT_OK ||
        baseNameSize == 0 ||
        talos_rt_cached_vpi_type(context, cursor, &baseType) != TALOS_RT_OK)
      return false;
    name.assign(reinterpret_cast<const char *>(baseName), baseNameSize);
    const bool namespaceBase =
        baseType == vpiPackage || baseType == vpiClassDefn;
    bool first = true;
    for (auto component = components.rbegin(); component != components.rend();
         ++component) {
      if (!first || !namespaceBase)
        name.push_back('.');
      else if (name.size() < 2 || name.compare(name.size() - 2, 2, "::") != 0)
        name.append("::");
      name.append(component->name);
      first = false;
    }
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not materialize statement full name",
             vpiSystem);
    return false;
  }
}

talos_rt_status
vpi::findMatchingDesignObject(VPIState *state, talos_rt_design_cursor_v1 cursor,
                              talos::reflection::VPIObjectSetID targets,
                              talos_rt_design_cursor_v1 *outCursor) {
  while (cursor.offset != 0) {
    talos_rt_design_info_v1 info{};
    talos_rt_status status =
        talos_rt_cached_design_info(state->context, cursor, &info);
    if (status != TALOS_RT_OK)
      return status;
    uint32_t exact =
        static_cast<uint32_t>(exactTypeFor(state, cursor, info.kind));
    // Static reflection records and lexically anchored backing records have a
    // physical scope owner only so the pointer-free database can validate and
    // reach every record. Their VPI ownership is carried exclusively by
    // generated relation records.
    if (info.kind != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        (info.capabilities & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) == 0 &&
        talos::reflection::vpiObjectSetContains(targets, exact)) {
      *outCursor = cursor;
      return TALOS_RT_OK;
    }
    status = talos_rt_cached_design_sibling(state->context, cursor, &cursor);
    if (status != TALOS_RT_OK)
      return status;
  }
  return TALOS_RT_EOF;
}

namespace {

std::string_view statementIdentifier(std::string_view name) {
  if (name.empty() || name.front() != '\\')
    return name;
  name.remove_prefix(1);
  constexpr std::string_view whitespace = " \t\r\n\f\v";
  size_t end = name.find_first_of(whitespace);
  if (end != std::string_view::npos &&
      name.find_first_not_of(whitespace, end) != std::string_view::npos)
    return {};
  return name.substr(0, end);
}

} // namespace

// Follow only the scoped statements owned by this exact scope. Containment
// can introduce extra named components, such as an assertion label.
std::optional<StatementNameMatch>
vpi::lookupStatementPath(VPIState *state, talos_rt_design_cursor_v1 owner,
                         bool statementOwner, std::string_view path) {
  TALOS_RT_TRY {
    auto *context = state->context;
    std::vector<StatementNameComponent> components;
    while (!path.empty()) {
      VPIRelationRange range{};
      if (talos_rt_cached_vpi_relation_range(context, owner, vpiInternalScope,
                                             true, &range) != TALOS_RT_OK)
        return std::nullopt;
      std::optional<StatementNameMatch> match;
      std::string_view rest;
      for (uint64_t i = 0; i != range.count; ++i) {
        talos_rt_design_cursor_v1 child{};
        uint32_t kind = 0;
        bool statement = false;
        if (talos_rt_cached_vpi_relation_target(context, range.first + i,
                                                &child, &kind,
                                                &statement) != TALOS_RT_OK ||
            !statement)
          continue;
        auto parent = child;
        components.clear();
        if (!collectStatementName(
                context, parent, statementOwner ? owner.offset : 0, components))
          continue;
        std::string_view suffix = path;
        bool matches = true;
        for (auto component = components.rbegin();
             component != components.rend(); ++component) {
          size_t separator = hierarchySeparator(suffix);
          if (suffix.empty() ||
              statementIdentifier(suffix.substr(0, separator)) !=
                  statementIdentifier(component->name) ||
              (separator != std::string_view::npos &&
               (suffix[separator] != '.' || separator + 1 == suffix.size()))) {
            matches = false;
            break;
          }
          suffix = separator == std::string_view::npos
                       ? std::string_view{}
                       : suffix.substr(separator + 1);
          if (!suffix.empty()) {
            bool isProtected = false;
            if (!fixedProtectionFor(state, component->cursor, isProtected))
              return std::nullopt;
            if (isProtected)
              return StatementNameMatch{component->cursor, 0, true};
          }
        }
        if (!matches)
          continue;
        if (match)
          return std::nullopt;
        match = StatementNameMatch{child, kind, false};
        rest = suffix;
      }
      if (!match || rest.empty())
        return match;
      owner = match->cursor;
      statementOwner = true;
      path = rest;
    }
    return std::nullopt;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not resolve a statement scope name", vpiSystem);
    return std::nullopt;
  }
}

bool vpi::statementScopeAllowsLookup(__vpiHandle *scope) {
  auto *context = scope->owner->context;
  auto cursor = scope->cursor;
  bool isScope = false;
  if (talos_rt_cached_vpi_statement_is_scope(context, cursor, &isScope) !=
          TALOS_RT_OK ||
      !isScope)
    return false;
  bool statement = true;
  while (statement)
    if (talos_rt_cached_vpi_statement_enclosing_scope(
            context, cursor, &cursor, &statement) != TALOS_RT_OK)
      return false;
  const uint8_t *data = nullptr;
  uint64_t size = 0;
  return talos_rt_cached_design_name(context, cursor, &data, &size) ==
             TALOS_RT_OK &&
         size &&
         !talos::reflection::isVPICompilationUnitName(
             std::string_view(reinterpret_cast<const char *>(data), size));
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_get(PLI_INT32 property,
                                              vpiHandle opaque) {
  VPICallScope vpiCallScope;
  if (!opaque) {
    VPIState *state = requireState();
    if (!state)
      return vpiUndefined;
    if (property == vpiCompatibilityMode)
      return vpiMode1800v2009;
    if (property != vpiTimeUnit && property != vpiTimePrecision) {
      setError(state, "invalid NULL VPI handle for property query");
      return vpiUndefined;
    }
    // IEEE 1800-2023 37.10 detail 7 uses only instantiated modules. Timing
    // APIs continue to convert scheduler ticks using the full design scale.
    if (!state->moduleTimePrecision) {
      int32_t exponent = 0;
      if (!globalTimeExponent(state, exponent))
        return vpiUndefined;
      state->moduleTimePrecision =
          talos_rt_cached_vpi_module_time_precision(state->context)
              .value_or(exponent);
    }
    return *state->moduleTimePrecision;
  }
  __vpiHandle *handle = findHandle(opaque);
  if (!handle)
    return vpiUndefined;
  if (property == vpiType)
    return vpiTypeForHandle(handle);
  const auto *propertyDescriptor = propertyFor(handle, property);
  if (!propertyDescriptor)
    return vpiUndefined;
  using PropertyValueKind = talos::reflection::VPIPropertyValueKind;
  if (propertyDescriptor->valueKind != PropertyValueKind::Boolean &&
      propertyDescriptor->valueKind != PropertyValueKind::Integer) {
    setError(handle->owner, "property is not a 32-bit integer VPI property",
             vpiNotice);
    return vpiUndefined;
  }
  if (property == vpiFsmStateCoverage) {
    auto *context = handle->owner->context;
    auto scope = talos_rt_cached_vpi_coverage_scope(context, handle->cursor);
    if (scope)
      if (auto count = talos_rt_coverage_fsm_instance_count(context, *scope))
        return *count;
    setError(handle->owner, "FSM coverage is unavailable for this VPI query",
             vpiNotice);
    return vpiUndefined;
  }
  // IEEE 1800-2023 38.34: "The scheduled event can be tested by calling
  // vpi_get() with the flag vpiScheduled." An event that occurred, or that
  // a later put with a delay mode removed, is no longer scheduled.
  if (property == vpiScheduled && handle->kind == VPIHandleKind::ScheduledEvent)
    return handle->owner->scheduledPuts.count(handle->cursor.offset) != 0;
  if (property == vpiTimeUnit || property == vpiTimePrecision) {
    auto scope = timeScopeFor(handle);
    if (!scope) {
      setError(handle->owner, "VPI object timescale metadata is unavailable",
               vpiNotice);
      return vpiUndefined;
    }
    return property == vpiTimeUnit ? scope->timeUnit : scope->timePrecision;
  }
  if (handle->form == VPIObjectForm::ContAssignBit) {
    if (property == vpiOffset) {
      if (handle->assignmentOffset <= INT32_MAX)
        return static_cast<PLI_INT32>(handle->assignmentOffset);
      setError(handle->owner,
               "assignment offset exceeds the integer query range", vpiNotice);
      return vpiUndefined;
    }
  }
  uint32_t inheritanceCaps = sourceInheritanceCapabilities(handle);
  if (property == vpiClassType &&
      (inheritanceCaps & TALOS_RT_DESIGN_CAP_LEXICAL_CLASS_TYPESPEC))
    return vpiUserDefinedClass;
  if (property == vpiLocalParam && isUnresolvedTypeAlias(handle)) {
    setError(handle->owner, "unresolved typedef is not a parameter declaration",
             vpiNotice);
    return vpiUndefined;
  }
  if ((property == vpiSize || property == vpiSigned ||
       property == vpiConstType || property == vpiScalar ||
       property == vpiVector || property == vpiArray || property == vpiPacked ||
       property == vpiArrayType || property == vpiIsMemory) &&
      rejectUnresolvedParameterQuery(handle))
    return vpiUndefined;
  if (property == vpiSize && handle->form == VPIObjectForm::Design &&
      !handle->statement &&
      (vpiTypeForHandle(handle) == vpiOperation ||
       vpiTypeForHandle(handle) == vpiFuncCall ||
       vpiTypeForHandle(handle) == vpiMethodFuncCall ||
       vpiTypeForHandle(handle) == vpiSysFuncCall)) {
    talos_rt_design_info_v1 info{};
    if (!infoFor(handle, info))
      return vpiUndefined;
    if (info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        !info.type_offset && !info.bit_width) {
      VPIExpressionInfo expression{};
      if (talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                         &expression) == TALOS_RT_OK &&
          talos::reflection::isVPIZeroReplication(
              expression.kind, expression.code, expression.sourceFlags))
        return 0;
      setError(handle->owner,
               "original expression has no elaborated result type", vpiNotice);
      return vpiUndefined;
    }
  }
  // IEEE 1800-2023 37.42: vpiUserDefn is true for a user-defined system
  // task or function call, false for a built-in one.
  if (property == vpiUserDefn && handle->form == VPIObjectForm::Design &&
      (vpiTypeForHandle(handle) == vpiSysTaskCall ||
       (handle->statement && vpiTypeForHandle(handle) == vpiSysFuncCall)))
    return userTaskForHandle(handle) ? 1 : 0;
  if (property == vpiUserDefn && handle->form == VPIObjectForm::Design &&
      !handle->statement && vpiTypeForHandle(handle) == vpiSysFuncCall) {
    VPIExpressionInfo expression{};
    if (talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                       &expression) == TALOS_RT_OK)
      return 0;
  }
  if (property == vpiFuncType && handle->form == VPIObjectForm::Design &&
      !handle->statement &&
      talos::reflection::isVPILexicalFunctionCall(vpiTypeForHandle(handle))) {
    VPIExpressionInfo expression{};
    talos_rt_design_semantic_type_info_v1 semantic{};
    if (talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                       &expression) == TALOS_RT_OK &&
        talos_rt_cached_design_semantic_type_info(handle->owner->context,
                                                  expression.semantic,
                                                  &semantic) == TALOS_RT_OK) {
      switch (semantic.kind) {
      case TALOS_RT_DESIGN_SEMANTIC_INT:
      case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
        return vpiIntFunc;
      case TALOS_RT_DESIGN_SEMANTIC_TIME:
        return vpiTimeFunc;
      default:
        return (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED)
                   ? vpiSizedSignedFunc
                   : vpiSizedFunc;
      }
    }
  }
  // Synthetic constants own their representation independently of immutable
  // declaration records. Exact-kind image properties apply only to Design
  // occurrences; range/index constants and copied messages remain synthetic.
  if (property == vpiConstType) {
    if (handle->form == VPIObjectForm::SnapshotValue)
      return handle->snapshot->constType;
    if (handle->form == VPIObjectForm::IntegralConstant)
      return vpiIntConst;
  }
  VPIFixedPropertyValue optional{};
  const auto optionalStatus =
      optionalPropertyFor(handle, propertyDescriptor, optional);
  if (optionalStatus == TALOS_RT_OK)
    return static_cast<PLI_INT32>(optional.payload);
  if (optionalStatus != TALOS_RT_EOF)
    return vpiUndefined;
  if (handle->form == VPIObjectForm::Design &&
      vpiTypeForHandle(handle) == vpiFunction &&
      (property == vpiSize || property == vpiSigned)) {
    VPIFixedPropertyValue value{};
    if (property == vpiSize && talos_rt_cached_vpi_fixed_property(
                                   handle->owner->context, handle->cursor,
                                   vpiSize, &value) == TALOS_RT_OK)
      return static_cast<PLI_INT32>(value.payload);
    return functionReturnProperty(handle, property);
  }
  if (propertyDescriptor->realization ==
          talos::reflection::VPIPropertyRealization::FixedImage ||
      propertyDescriptor->realization ==
          talos::reflection::VPIPropertyRealization::DefinitionImage) {
    // Registration handles have no source protection. Dynamic class objects
    // inherit protection from their allocated type; declarations use the image.
    if (handle->kind != VPIHandleKind::Object && property == vpiIsProtected)
      return 0;
    if ((handle->form == VPIObjectForm::Thread ||
         handle->form == VPIObjectForm::Frame) &&
        property == vpiIsProtected)
      return 0;
    if (handle->form == VPIObjectForm::SnapshotValue) {
      if (property == vpiOpType && handle->snapshot->opType)
        return handle->snapshot->opType;
      if (property == vpiIsProtected)
        return 0;
      setError(handle->owner, "snapshot has no source declaration property",
               vpiNotice);
      return vpiUndefined;
    }
    if (handle->form == VPIObjectForm::ClassObject &&
        property == vpiIsProtected)
      return handle->protectedObject;
    VPIFixedPropertyValue value{};
    // IEEE 1800-2023 E.4 to E.7: only a module under a delay-mode directive has
    // a record of one.
    if (property == vpiDefDelayMode && handle->form == VPIObjectForm::Design &&
        talos_rt_cached_vpi_fixed_property(handle->owner->context,
                                           handle->cursor, property,
                                           &value) != TALOS_RT_OK)
      return vpiDelayModeNone;
    if (!fixedPropertyFor(handle, *propertyDescriptor, value))
      return vpiUndefined;
    if (value.kind != static_cast<uint8_t>(propertyDescriptor->valueKind)) {
      setError(handle->owner, "fixed VPI property value kind mismatch",
               vpiInternal);
      return vpiUndefined;
    }
    return static_cast<PLI_INT32>(value.payload);
  }
  if (propertyDescriptor->realization ==
      talos::reflection::VPIPropertyRealization::IndexedImage) {
    uint32_t value = 0;
    return indexedImagePropertyFor(handle, *propertyDescriptor, value)
               ? static_cast<PLI_INT32>(value)
               : vpiUndefined;
  }
  // IEEE 1800-2023 22.9. The derived form is used for packages,
  // including compilation units, which have no input ports.
  if (property == vpiUnconnDrive)
    return vpiHighZ;
  if (property == vpiLocalVarDecls && handle->statement) {
    bool isScope = false;
    if (talos_rt_cached_vpi_statement_is_scope(
            handle->owner->context, handle->cursor, &isScope) != TALOS_RT_OK) {
      setError(handle->owner, "for statement scope lookup failed", vpiInternal);
      return vpiUndefined;
    }
    // IEEE 1800-2023 37.12 detail2 makes these the same immutable fact.
    return isScope;
  }
  // Allocation provenance belongs to the handle rather than its exact kind:
  // an indexed variable has the lifetime of the object it selects.
  if (property == vpiAllocScheme)
    return handle->allocationScheme;
  if (property == vpiActive && handle->form == VPIObjectForm::Thread)
    return sourceThread(handle->owner,
                        talos_rt_v1_process_current(handle->owner->context)) ==
           handle->logicalProcess;
  if (property == vpiActive && handle->form == VPIObjectForm::Frame) {
    ContextMutexLock lock(handle->owner->context);
    return topFrame(handle->owner,
                    handle->owner->context->activeLogicalProcessToken) ==
           handle->frameActivation;
  }
  if (property == vpiIteratorType && handle->kind == VPIHandleKind::Iterator)
    return handle->iteratorType;
  // Released and reclaimed handles fail findHandle() above. A live variable
  // or frame handle is therefore valid at the instant of this query.
  if (property == vpiValid)
    return 1;
  // The current runtime object representations cover the two non-transient
  // vpiHasActual cases in IEEE 1800-2023 37.61 detail 3. Objects reached in an
  // elaborated context have an actual; objects reached lexically from a class
  // definition do not. Indexed and relation-derived handles preserve that
  // provenance when they are created. Automatic declarations additionally need
  // storage bound to the current activation; other live transient forms already
  // passed their lifetime checks above.
  if (property == vpiHasActual) {
    VPIExpressionInfo event{};
    if (vpiTypeForHandle(handle) == vpiNamedEvent &&
        handle->form == VPIObjectForm::Design &&
        talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                       &event) == TALOS_RT_OK &&
        event.sourceOnly) {
      talos_rt_design_cursor_v1 prefix{}, actual{};
      if (!readClockingPrefix(handle, vpiClockingBlock, prefix))
        return 0;
      __vpiHandle clock;
      clock.owner = handle->owner;
      clock.cursor = prefix;
      clock.exactVpiType = vpiClockingBlock;
      inheritExpressionContext(clock, *handle);
      return readVirtualClockingActual(&clock, actual);
    }
    talos_rt_design_info_v1 info{};
    if (handle->classDefinitionOrigin ||
        (handle->form == VPIObjectForm::Design && infoFor(handle, info) &&
         (isSourceClassProperty(info) || isAssertionLocal(info))))
      return 0;
    if (frameLocalInfo(handle, info)) {
      auto frame = handle->owner->frames.find(handle->frameActivation);
      if (frame == handle->owner->frames.end())
        return 0;
      auto bound =
          frame->second.localReferences.find(handle->localDeclarationID);
      return bound != frame->second.localReferences.end() &&
             readFrameReference(handle->owner, bound->second, handle->cursor,
                                info, 0, info.bit_width, nullptr,
                                nullptr) == TALOS_RT_OK;
    }
    VPIClassMemberBinding member{};
    if (talos_rt_cached_vpi_class_member(handle->owner->context, handle->cursor,
                                         &member) == TALOS_RT_OK)
      return member.isStatic || handle->dynamicObject != nullptr;
    return 1;
  }
  // Class methods are always automatic. Variable objects derive their
  // declaration lifetime from allocation provenance because the same exact
  // VPI kind may denote persistent storage, an automatic frame local, or a
  // dynamic class property. Named-event declarations and arrays are handled
  // by the fixed-image dispatch above so lexical queries remain valid without
  // a live frame.
  if (property == vpiAutomatic) {
    talos_rt_design_info_v1 localInfo{};
    if (frameLocalInfo(handle, localInfo) || isAssertionLocal(localInfo))
      return 1;
    const uint32_t objectType = static_cast<uint32_t>(vpiTypeForHandle(handle));
    if (objectType == vpiClassDefn || objectType == vpiClassTypespec)
      return 1;
    VPIClassMemberBinding member{};
    if (talos_rt_cached_vpi_class_member(handle->owner->context, handle->cursor,
                                         &member) == TALOS_RT_OK &&
        !member.isMethod)
      return !member.isStatic;
    if (isVariableVPIKind(objectType))
      return handle->allocationScheme == vpiOtherScheme ? 0 : 1;
  }
  // propertyFor() already rejected protected sources. The applicable legacy
  // scope property has the canonical false value in every other case.
  if (property == vpiProtected)
    return 0;
  uint32_t objectType = static_cast<uint32_t>(vpiTypeForHandle(handle));
  if (property == vpiIsModPort) {
    talos_rt_design_cursor_v1 semantic{};
    talos_rt_design_semantic_type_info_v1 info{};
    if (!semanticCursorFor(handle, semantic) ||
        !semanticTypeInfo(handle, semantic, info) ||
        info.kind != TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE) {
      setError(handle->owner,
               "virtual interface VPI type metadata is unavailable", vpiNotice);
      return vpiUndefined;
    }
    return info.modport_size != 0;
  }
  if (handle->form == VPIObjectForm::SnapshotValue) {
    if (property == vpiSigned && handle->snapshot->unsignedIndex)
      return 0;
    if (property == vpiOpType && handle->snapshot->opType)
      return handle->snapshot->opType;
    if (property == vpiSize) {
      if (!handle->snapshot->sizeKnown) {
        setError(handle->owner, "snapshot has no fixed source bit size",
                 vpiNotice);
        return vpiUndefined;
      }
      uint64_t size = handle->snapshot->bitWidth;
      if (handle->snapshot->variableView) {
        talos_rt_design_semantic_type_info_v1 info{};
        if (!semanticTypeInfo(handle, handle->snapshot->semantic, info))
          return vpiUndefined;
        if (objectType == vpiRegArray) {
          if (!snapshotArraySize(handle, size))
            return vpiUndefined;
        } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT ||
                   info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION)
          size = info.edge_count;
        else if (objectType == vpiStringVar)
          size = handle->snapshot->string.size();
      }
      return static_cast<PLI_INT32>(std::min<uint64_t>(size, INT32_MAX));
    }
    if (property == vpiConstType)
      return handle->snapshot->constType;
    if (property == vpiStructUnionMember) {
      const auto *parent = handle->snapshot->parent;
      return !handle->snapshot->bitSelection && parent &&
             (parent->exactType == vpiStructVar ||
              parent->exactType == vpiUnionVar);
    }
  }
  if (property == vpiSize &&
      (objectType == vpiStringVar || objectType == vpiRefObj)) {
    talos_rt_design_info_v1 info{};
    VPIObjectForm form = handle->form;
    talos_rt_design_cursor_v1 cursor = handle->cursor;
    uint64_t selectionBitOffset = handle->selectionBitOffset;
    uint32_t sourceType = objectType;
    if (objectType == vpiRefObj) {
      VPIRefActualValueSource actual{};
      if (!refActualValueSource(handle, actual))
        return vpiUndefined;
      info = actual.info;
      form = VPIObjectForm::Design;
      cursor = actual.cursor;
      selectionBitOffset = 0;
      sourceType = actual.exactType;
    } else if (!infoFor(handle, info)) {
      return vpiUndefined;
    }
    if (sourceType != vpiStringVar)
      return static_cast<PLI_INT32>(
          std::min<uint64_t>(info.bit_width, INT32_MAX));
    PLI_INT32 length = vpiUndefined;
    return managedStringLength(handle, info, form, cursor, selectionBitOffset,
                               length)
               ? length
               : vpiUndefined;
  }
  if (handle->kind == VPIHandleKind::Object &&
      handle->form == VPIObjectForm::IntegralConstant) {
    if (!propertyFor(handle, property))
      return vpiUndefined;
    if (property == vpiSize)
      return 64;
    if (property == vpiConstType)
      return vpiIntConst;
    setError(handle->owner, "unsupported integral-constant VPI property",
             vpiNotice);
    return vpiUndefined;
  }
  VPIExpressionInfo expression{};
  if (handle->form == VPIObjectForm::Design &&
      talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                     &expression) == TALOS_RT_OK) {
    if (!propertyFor(handle, property))
      return vpiUndefined;
    if (expression.sourceOnly &&
        (property == vpiSize || property == vpiSigned)) {
      if (talos::reflection::isVPIZeroReplication(
              expression.kind, expression.code, expression.sourceFlags))
        return 0;
      setError(handle->owner, "source expression has no elaborated result type",
               vpiNotice);
      return vpiUndefined;
    }
    if (property == vpiSize)
      return static_cast<PLI_INT32>(
          std::min<uint64_t>(expression.bitWidth, INT32_MAX));
    if (property == vpiOpType || property == vpiConstType ||
        property == vpiIndexedPartSelectType)
      return property == vpiConstType &&
                     talos::reflection::isVPIUnbasedLiteralCode(expression.code)
                 ? vpiIntConst
                 : expression.code;
    if (property == vpiConstantSelect)
      return expression.constantSelect;
    if (property == vpiSigned) {
      talos_rt_design_semantic_type_info_v1 semantic{};
      if (talos_rt_cached_design_semantic_type_info(handle->owner->context,
                                                    expression.semantic,
                                                    &semantic) != TALOS_RT_OK)
        return vpiUndefined;
      return (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0;
    }
  }
  if (handle->kind == VPIHandleKind::Object &&
      (property == vpiArrayMember || property == vpiPackedArrayMember ||
       property == vpiConstantSelect || property == vpiSigned)) {
    if (!propertyFor(handle, property))
      return vpiUndefined;
    if (property == vpiArrayMember)
      return isIndexedArrayMember(handle);
    if (property == vpiPackedArrayMember)
      return isIndexedPackedArrayMember(handle, objectType);
    if (property == vpiConstantSelect)
      return handle->form == VPIObjectForm::Design ||
             handle->form == VPIObjectForm::Indexed;
    if (objectType == vpiNetBit || objectType == vpiRegBit)
      return 0;
    talos_rt_design_cursor_v1 semanticCursor{};
    if (semanticCursorFor(handle, semanticCursor)) {
      talos_rt_design_semantic_type_info_v1 semantic{};
      if (!semanticTypeInfo(handle, semanticCursor, semantic))
        return vpiUndefined;
      return (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0;
    }
    talos_rt_design_info_v1 info{};
    if (!infoFor(handle, info) || info.type_offset == 0)
      return vpiUndefined;
    talos_rt_design_type_info_v1 type{};
    if (talos_rt_cached_design_type_info(
            handle->owner->context, {info.type_offset}, &type) != TALOS_RT_OK)
      return vpiUndefined;
    return (type.flags & TALOS_RT_DESIGN_TYPE_SIGNED) != 0;
  }
  if (handle->liveArrayRange && property == vpiSize) {
    if (!propertyFor(handle, property))
      return vpiUndefined;
    int64_t left = 0, right = 0;
    uint64_t count = 0;
    return liveArrayRangeBounds(handle, left, right, count)
               ? static_cast<PLI_INT32>(std::min<uint64_t>(count, INT32_MAX))
               : vpiUndefined;
  }
  if (handle->kind == VPIHandleKind::Object &&
      (isSemanticObjectForm(handle->form) || isTypespecVPIKind(objectType) ||
       (handle->form == VPIObjectForm::SnapshotValue &&
        (property == vpiPacked || property == vpiTagged ||
         property == vpiArrayType || property == vpiIsProtected))) &&
      property != vpiLineNo) {
    if (!propertyFor(handle, property))
      return vpiUndefined;
    talos_rt_design_cursor_v1 semantic{};
    if (!semanticCursorFor(handle, semantic))
      return vpiUndefined;
    talos_rt_design_semantic_type_info_v1 info{};
    if (!semanticTypeInfo(handle, semantic, info))
      return vpiUndefined;
    auto extent = [&]() -> uint64_t {
      if (isEmptyDimension(info.kind))
        return 0;
      uint64_t distance = info.range_left >= info.range_right
                              ? static_cast<uint64_t>(info.range_left) -
                                    static_cast<uint64_t>(info.range_right)
                              : static_cast<uint64_t>(info.range_right) -
                                    static_cast<uint64_t>(info.range_left);
      return distance == UINT64_MAX ? UINT64_MAX : distance + 1;
    };
    switch (property) {
    case vpiClassType:
      switch (info.kind) {
      case TALOS_RT_DESIGN_SEMANTIC_CLASS:
        return vpiUserDefinedClass;
      case TALOS_RT_DESIGN_SEMANTIC_MAILBOX:
        return vpiMailboxClass;
      case TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE:
        return vpiSemaphoreClass;
      case TALOS_RT_DESIGN_SEMANTIC_PROCESS:
        return vpiProcessClass;
      default:
        return vpiUndefined;
      }
    case vpiSize: {
      uint64_t size = 0;
      if (handle->form == VPIObjectForm::IntegralConstant)
        size = 64;
      else if (handle->form == VPIObjectForm::Range)
        size = extent();
      else if (info.bit_width != 0)
        size = info.bit_width;
      else if ((info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0)
        size = extent();
      return static_cast<PLI_INT32>(std::min<uint64_t>(size, INT32_MAX));
    }
    case vpiPacked:
      return info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
             info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION;
    case vpiTagged:
      return (info.flags & TALOS_RT_DESIGN_SEMANTIC_TAGGED) != 0;
    case vpiVector:
      return isDimensionForTypespec(objectType, info.kind, info.flags,
                                    handle->suppressSemanticDimension);
    case vpiArrayType:
      if (info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY)
        return vpiStaticArray;
      if (info.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY)
        return vpiDynamicArray;
      if (info.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY)
        return vpiAssocArray;
      if (info.kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE)
        return vpiQueueArray;
      return vpiUndefined;
    case vpiRandType:
      if (handle->form == VPIObjectForm::TypespecMember) {
        talos_rt_design_semantic_type_edge_v1 edge{};
        if (!semanticEdge(handle, handle->semanticCursor, handle->semanticEdge,
                          edge))
          return vpiUndefined;
        if (edge.flags >= TALOS_RT_DESIGN_SEMANTIC_EDGE_NOT_RANDOM &&
            edge.flags <= TALOS_RT_DESIGN_SEMANTIC_EDGE_RANDOM_CYCLIC)
          return static_cast<PLI_INT32>(edge.flags);
        setError(handle->owner,
                 "typespec member has invalid randomization metadata",
                 vpiInternal);
        return vpiUndefined;
      }
      return vpiUndefined;
    case vpiConstType:
      return vpiIntConst;
    case vpiIsProtected:
      return 0;
    default:
      setError(handle->owner, "unsupported semantic VPI property", vpiNotice);
      return vpiUndefined;
    }
  }
  if (handle->kind == VPIHandleKind::Object && property == vpiConstType &&
      (objectType == vpiParameter || objectType == vpiSpecParam)) {
    VPIFrozenValue frozen{};
    if (talos_rt_cached_vpi_frozen_value(handle->owner->context,
                                         handle->cursor, &frozen) ==
            TALOS_RT_OK &&
        frozen.kindAndFlags == uint32_t(talos::reflection::FrozenValueKind::Real))
      return vpiRealConst;
    // Frozen packed parameters are normalized binary planes in the image.
    // Their closest scalar VPI constant representation is an integer; source
    // literal radix is intentionally not guessed after elaboration.
    return vpiIntConst;
  }
  if (handle->kind != VPIHandleKind::Object) {
    setError(handle->owner, "unsupported property for VPI handle kind",
             vpiNotice);
    return vpiUndefined;
  }
  if (property == vpiStructUnionMember) {
    if (!propertyFor(handle, property))
      return vpiUndefined;
    return handle->form == VPIObjectForm::Indexed &&
           !handle->selectionSteps.empty() &&
           handle->selectionSteps.back().memberSelection;
  }
  if (property == vpiArray || property == vpiIsMemory ||
      property == vpiPacked || property == vpiTagged ||
      property == vpiArrayType || property == vpiRandType ||
      property == vpiIsRandomized) {
    // The current physical image has no class-instance variable records and
    // therefore no source rand/randc declaration or active-randomization bit.
    // Every physical variable represented here is exactly non-random until
    // those immutable/dynamic fields are added; semantic aggregate members
    // are handled above from their edge metadata.
    if (property == vpiRandType)
      return vpiNotRand;
    if (property == vpiIsRandomized)
      return 0;

    if (property == vpiArray)
      return isIndexedArrayMember(handle);

    if (property == vpiIsMemory || property == vpiArrayType) {
      // Arrays of virtual interfaces and arrays with a dynamic, queue or
      // associative dimension have no complete physical unpacked-array type:
      // their shape is semantic (a managed container reference in storage).
      talos_rt_design_cursor_v1 semantic{};
      talos_rt_design_semantic_type_info_v1 type{};
      talos_rt_design_info_v1 declaration{};
      if (semanticCursorFor(handle, semantic) &&
          semanticTypeInfo(handle, semantic, type) &&
          (isManagedArrayKind(type.kind) ||
           isVirtualInterfaceSequence(handle, semantic) ||
           hasManagedArrayDimensionBelow(handle, semantic) ||
           (type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY &&
            infoFor(handle, declaration) && isAssertionLocal(declaration)))) {
        if (property == vpiArrayType) {
          if (type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY)
            return vpiStaticArray;
          if (type.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY)
            return vpiDynamicArray;
          if (type.kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE)
            return vpiQueueArray;
          if (type.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY)
            return vpiAssocArray;
        } else {
          // IEEE 1800-2023 Annex K (vpi_user.h): vpiIsMemory is TRUE for a
          // one-dimensional array; an array whose element is an array has
          // more dimensions.
          talos_rt_design_cursor_v1 child{};
          talos_rt_design_semantic_type_info_v1 childType{};
          return semanticElement(handle, semantic, child) &&
                 semanticTypeInfo(handle, child, childType) &&
                 childType.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY &&
                 !isManagedArrayKind(childType.kind);
        }
      }
    }

    if (property == vpiIsMemory) {
      // IEEE 1800-2023 37.20 generalizes the legacy memory object to a
      // one-dimensional vpiRegArray/vpiArrayVar; no leaf-type restriction
      // remains after that generalization.
      uint32_t dimensions = 0;
      if (!physicalUnpackedArrayDimensions(handle, dimensions))
        return vpiUndefined;
      return dimensions == 1;
    }

    if (property == vpiArrayType) {
      uint32_t dimensions = 0;
      if (!physicalUnpackedArrayDimensions(handle, dimensions))
        return vpiUndefined;
      if (dimensions != 0)
        return vpiStaticArray;
      setError(handle->owner,
               "vpiRegArray object has no physical unpacked-array type",
               vpiInternal);
      return vpiUndefined;
    }

    if (property == vpiPacked) {
      const auto *access = talos::reflection::findVPIIndexedAccess(
          static_cast<uint32_t>(vpiTypeForHandle(handle)));
      if (access &&
          access->accessKind ==
              talos::reflection::VPIIndexedAccessKind::RelationElement) {
        talos_rt_design_cursor_v1 semantic{};
        talos_rt_design_semantic_type_info_v1 semanticInfo{};
        if (!semanticCursorFor(handle, semantic) ||
            !semanticTypeInfo(handle, semantic, semanticInfo))
          return vpiUndefined;
        return semanticInfo.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY;
      }
    }

    talos_rt_design_type_info_v1 type{};
    if (!physicalTypeInfo(handle, type))
      return vpiUndefined;
    // IEEE 1800-2023 7.3.2, 37.26: only a tagged union is tagged; a struct
    // answers FALSE.
    if (property == vpiTagged)
      return type.kind == TALOS_RT_DESIGN_TYPE_UNION &&
             (type.flags & TALOS_RT_DESIGN_TYPE_TAGGED) != 0;
    return (type.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0;
  }
  if (property == vpiSize) {
    if (!propertyFor(handle, property))
      return vpiUndefined;
    if (handle->statement) {
      const auto type = vpiTypeForHandle(handle);
      if (type == vpiFuncCall || type == vpiMethodFuncCall ||
          type == vpiSysFuncCall) {
        setError(handle->owner, "call statement has no result type metadata",
                 vpiNotice);
        return vpiUndefined;
      }
      return 0;
    }
    talos_rt_design_info_v1 info{};
    if (!infoFor(handle, info))
      return vpiUndefined;
    uint32_t exactType = static_cast<uint32_t>(vpiTypeForHandle(handle));
    talos_rt_design_cursor_v1 semantic{};
    if (exactType == vpiStructVar || exactType == vpiUnionVar ||
        exactType == vpiStructNet || exactType == vpiUnionNet) {
      talos_rt_design_semantic_type_info_v1 aggregate{};
      if (semanticCursorFor(handle, semantic) &&
          semanticTypeInfo(handle, semantic, aggregate) &&
          (aggregate.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT ||
           aggregate.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION))
        return static_cast<PLI_INT32>(
            std::min<uint32_t>(aggregate.edge_count, INT32_MAX));
    }
    if (isAssertionLocal(info) && exactType == vpiRegArray) {
      VPIFixedArrayShape shape;
      if (semanticCursorFor(handle, semantic) &&
          !hasManagedArrayDimensionBelow(handle, semantic) &&
          fixedArrayShape(handle, shape) && !shape.dimensions.empty())
        return static_cast<PLI_INT32>(
            std::min<uint64_t>(shape.count, INT32_MAX));
      setError(handle->owner,
               "assertion local declaration has no value-dependent size",
               vpiNotice);
      return vpiUndefined;
    }
    if (isSourceClassProperty(info) || isAssertionLocal(info)) {
      uint64_t width = 0;
      if (semanticCursorFor(handle, semantic) &&
          talos_rt_cached_design_semantic_bit_width(
              handle->owner->context, semantic, &width) == TALOS_RT_OK)
        return static_cast<PLI_INT32>(std::min<uint64_t>(width, INT32_MAX));
      setError(handle->owner,
               isAssertionLocal(info)
                   ? "assertion local declaration has no value-dependent size"
                   : "lexical class property has no value-dependent size",
               vpiNotice);
      return vpiUndefined;
    }
    if (exactType == vpiRegArray && semanticCursorFor(handle, semantic) &&
        isVirtualInterfaceSequence(handle, semantic)) {
      std::vector<std::vector<VPISelectionStep>> selections;
      if (!collectInterfaceArraySelections(handle, selections))
        return vpiUndefined;
      return static_cast<PLI_INT32>(
          std::min<size_t>(selections.size(), INT32_MAX));
    }
    talos_rt_design_semantic_type_info_v1 container{};
    if (exactType == vpiRegArray && semanticCursorFor(handle, semantic) &&
        semanticTypeInfo(handle, semantic, container) &&
        (isManagedArrayKind(container.kind) ||
         hasManagedArrayDimensionBelow(handle, semantic))) {
      uint64_t count = 0;
      if (!managedArrayElementCount(handle, semantic, count))
        return vpiUndefined;
      return static_cast<PLI_INT32>(std::min<uint64_t>(count, INT32_MAX));
    }
    if (exactType == vpiNetArray) {
      // IEEE 1800-2023 37.16 detail 24 counts the nets declared in an
      // array, including when the value of each net is itself an array.
      VPIFixedArrayShape shape;
      if (netArrayShape(handle, shape) && !shape.dimensions.empty())
        return static_cast<PLI_INT32>(
            std::min<uint64_t>(shape.count, INT32_MAX));
    }
    if ((exactType == vpiRegArray || exactType == vpiNetArray ||
         exactType == vpiInterconnectArray) &&
        info.type_offset != 0) {
      talos_rt_design_type_info_v1 type{};
      if (talos_rt_cached_design_type_info(
              handle->owner->context, {info.type_offset}, &type) != TALOS_RT_OK)
        return vpiUndefined;
      if (type.kind == TALOS_RT_DESIGN_TYPE_ARRAY &&
          (type.flags & TALOS_RT_DESIGN_TYPE_PACKED) == 0) {
        uint64_t count = 0;
        if (!unpackedArrayElementCount(handle, {info.type_offset}, count)) {
          setError(handle->owner, "invalid unpacked-array VPI size metadata",
                   vpiInternal);
          return vpiUndefined;
        }
        return static_cast<PLI_INT32>(std::min<uint64_t>(count, INT32_MAX));
      }
    }
    return info.kind == TALOS_RT_DESIGN_RECORD_SCOPE
               ? 0
               : static_cast<PLI_INT32>(
                     std::min<uint64_t>(info.bit_width, INT32_MAX));
  }
  if (property == vpiTermIndex) {
    if (!propertyFor(handle, property))
      return vpiUndefined;
    auto *context = handle->owner->context;
    VPIRelationRange owner{}, terminals{};
    talos_rt_design_cursor_v1 primitive{};
    uint32_t kind = 0;
    bool statement = false;
    if (talos_rt_cached_vpi_relation_range(context, handle->cursor,
                                           vpiPrimitive, false,
                                           &owner) == TALOS_RT_OK &&
        owner.count == 1 &&
        talos_rt_cached_vpi_relation_target(context, owner.first, &primitive,
                                            &kind, &statement) == TALOS_RT_OK &&
        !statement &&
        talos_rt_cached_vpi_relation_range(context, primitive, vpiPrimTerm,
                                           true, &terminals) == TALOS_RT_OK) {
      // The validated relation group is dense and is the terminal source order.
      // Reuse that ordinal instead of serializing one fixed fact per terminal.
      for (uint32_t index = 0; index != terminals.count; ++index) {
        talos_rt_design_cursor_v1 terminal{};
        if (talos_rt_cached_vpi_relation_target(
                context, terminals.first + index, &terminal, &kind,
                &statement) != TALOS_RT_OK)
          break;
        if (!statement && terminal.offset == handle->cursor.offset)
          return static_cast<PLI_INT32>(index);
      }
    }
    setError(handle->owner, "primitive terminal source order is unavailable",
             vpiNotice);
    return vpiUndefined;
  }
  if (property == vpiDirection || property == vpiPortIndex ||
      property == vpiPortType || property == vpiScalar ||
      property == vpiVector) {
    uint32_t exactType = handle->exactVpiType;
    if (exactType == 0 &&
        talos_rt_cached_vpi_type(handle->owner->context, handle->cursor,
                                 &exactType) == TALOS_RT_OK)
      handle->exactVpiType = exactType;
    if (!talos::reflection::findVPIProperty(exactType, property)) {
      setError(handle->owner, "property is not defined for this VPI object",
               vpiNotice);
      return vpiUndefined;
    }
    talos_rt_design_info_v1 info{};
    if (!infoFor(handle, info))
      return vpiUndefined;
    const bool isPort = info.kind == TALOS_RT_DESIGN_RECORD_PORT;
    if (property == vpiDirection) {
      if (exactType == vpiIODecl) {
        uint32_t direction =
            (info.capabilities & TALOS_RT_DESIGN_CAP_IO_DIRECTION_MASK) >>
            TALOS_RT_DESIGN_CAP_IO_DIRECTION_SHIFT;
        return direction == 0 ? vpiUndefined
                              : static_cast<PLI_INT32>(direction);
      }
      if (!isPort) {
        setError(handle->owner, "port property requested for non-port object",
                 vpiNotice);
        return vpiUndefined;
      }
      if ((info.capabilities & TALOS_RT_DESIGN_CAP_PORT_REF) != 0)
        return vpiRef;
      bool input = (info.capabilities & TALOS_RT_DESIGN_CAP_PORT_INPUT) != 0;
      bool output = (info.capabilities & TALOS_RT_DESIGN_CAP_PORT_OUTPUT) != 0;
      if (input && output)
        return vpiInout;
      return input ? vpiInput : vpiOutput;
    }
    if (property == vpiPortIndex) {
      if (!isPort) {
        setError(handle->owner, "port property requested for non-port object",
                 vpiNotice);
        return vpiUndefined;
      }
      return static_cast<PLI_INT32>(
          (info.capabilities & TALOS_RT_DESIGN_CAP_PORT_ORDINAL_MASK) >>
          TALOS_RT_DESIGN_CAP_PORT_ORDINAL_SHIFT);
    }
    if (property == vpiPortType) {
      if (!isPort) {
        setError(handle->owner, "port property requested for non-port object",
                 vpiNotice);
        return vpiUndefined;
      }
      return vpiPort;
    }
    if (isPort) {
      bool scalar = info.bit_width == 1;
      return property == vpiScalar ? static_cast<PLI_INT32>(scalar)
                                   : static_cast<PLI_INT32>(!scalar);
    }
    if (exactType == vpiNetBit || exactType == vpiRegBit)
      return property == vpiScalar;
    if (isAssertionLocal(info)) {
      talos_rt_design_cursor_v1 semantic{};
      talos_rt_design_semantic_type_info_v1 type{};
      if (!semanticCursorFor(handle, semantic) ||
          !semanticTypeInfo(handle, semantic, type))
        return vpiUndefined;
      while (type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
        talos_rt_design_cursor_v1 child{};
        if (!semanticElement(handle, semantic, child) ||
            !semanticTypeInfo(handle, child, type))
          return vpiUndefined;
        semantic = child;
      }
      if (type.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
          type.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
          type.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION)
        return property == vpiVector;
      if (type.kind < TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL ||
          type.kind > TALOS_RT_DESIGN_SEMANTIC_TIME)
        return 0;
      uint64_t width = 0;
      if (talos_rt_cached_design_semantic_bit_width(
              handle->owner->context, semantic, &width) != TALOS_RT_OK)
        return vpiUndefined;
      return property == vpiScalar ? width == 1 : width != 1;
    }
    VPIValueShape shape = VPIValueShape::Neither;
    if (!valueShapeFor(handle, info, shape))
      return vpiUndefined;
    return property == vpiScalar
               ? static_cast<PLI_INT32>(shape == VPIValueShape::Scalar)
               : static_cast<PLI_INT32>(shape == VPIValueShape::Vector);
  }
  if (property == vpiStartLine || property == vpiColumn ||
      property == vpiEndLine) {
    // IEEE 1800-2023 37.49. Assertion start coordinates share the existing
    // provenance. An end-column row alone denotes an endpoint on that line.
    VPIFixedPropertyValue endpoint{};
    if (property == vpiEndLine && talos_rt_cached_vpi_fixed_property(
                                      handle->owner->context, handle->cursor,
                                      vpiEndColumn, &endpoint) != TALOS_RT_OK)
      return vpiUndefined;
    const uint8_t *file = nullptr;
    uint64_t fileSize = 0;
    uint32_t line = 0, column = 0;
    if (talos_rt_cached_design_source(handle->owner->context, handle->cursor,
                                      &file, &fileSize, &line,
                                      &column) != TALOS_RT_OK ||
        !fileSize)
      return vpiUndefined;
    uint32_t coordinate = property == vpiColumn ? column : line;
    return static_cast<PLI_INT32>(std::min<uint32_t>(coordinate, INT32_MAX));
  }
  if (property == vpiLineNo) {
    // IEEE 1800-2023 37.16 detail 9. An implicit net has a source file
    // from its first reference, but no declaration line.
    VPIFixedPropertyValue implicit{};
    if (talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::NetPropertyObjects,
            propertyDescriptor->sourceType) &&
        talos_rt_cached_vpi_fixed_property(handle->owner->context,
                                           handle->cursor, vpiImplicitDecl,
                                           &implicit) == TALOS_RT_OK &&
        implicit.payload != 0)
      return 0;
    if (handle->originalTypeDefault) {
      VPITypeDefaultInfo original{};
      if (talos_rt_cached_vpi_type_default(
              handle->owner->context, handle->cursor, &original) != TALOS_RT_OK)
        return vpiUndefined;
      return original.line;
    }
    const uint8_t *file = nullptr;
    uint64_t fileSize = 0;
    uint32_t line = 0, column = 0;
    if (talos_rt_cached_design_source(handle->owner->context, handle->cursor,
                                      &file, &fileSize, &line,
                                      &column) != TALOS_RT_OK)
      return vpiUndefined;
    return static_cast<PLI_INT32>(std::min<uint32_t>(line, INT32_MAX));
  }
  setError(handle->owner, "unsupported integer VPI property", vpiNotice);
  return vpiUndefined;
}

extern "C" TALOS_VPI_EXPORT PLI_INT64 vpi_get64(PLI_INT32 property,
                                                vpiHandle opaque) {
  VPICallScope vpiCallScope;
  __vpiHandle *handle = findHandle(opaque);
  if (!handle)
    return vpiUndefined;
  const auto *descriptor = propertyFor(handle, property);
  if (!descriptor)
    return vpiUndefined;
  if (descriptor->valueKind != talos::reflection::VPIPropertyValueKind::Int64) {
    setError(handle->owner, "property is not a 64-bit integer VPI property",
             vpiNotice);
    return vpiUndefined;
  }
  VPIFixedPropertyValue optional{};
  const auto optionalStatus = optionalPropertyFor(handle, descriptor, optional);
  if (optionalStatus == TALOS_RT_OK)
    return static_cast<PLI_INT64>(optional.payload);
  if (optionalStatus != TALOS_RT_EOF)
    return vpiUndefined;
  if (descriptor->realization ==
          talos::reflection::VPIPropertyRealization::FixedImage ||
      descriptor->realization ==
          talos::reflection::VPIPropertyRealization::DefinitionImage) {
    VPIFixedPropertyValue value{};
    if (!fixedPropertyFor(handle, *descriptor, value) ||
        value.kind != static_cast<uint8_t>(descriptor->valueKind))
      return vpiUndefined;
    return static_cast<PLI_INT64>(value.payload);
  }
  if (property == vpiObjId && handle->form == VPIObjectForm::ClassObject)
    return static_cast<PLI_INT64>(handle->dynamicIdentity);
  if (property == vpiObjId && vpiTypeForHandle(handle) == vpiClassVar) {
    ContextTransaction transaction(handle->owner->context);
    ManagedExecutionScope managed(handle->owner->context);
    talos_rt_gc_lane_v1 *lane = managed.getLane();
    if (managed.getStatus() != TALOS_RT_OK || !lane ||
        talos_rt_managed_lane_context(lane) != handle->owner->context) {
      setError(handle->owner, "class VPI query cannot enter GC scope",
               vpiInternal);
      return vpiUndefined;
    }
    VPIClassReference reference;
    return readClassReference(handle, lane, reference)
               ? static_cast<PLI_INT64>(reference.identity)
               : vpiUndefined;
  }
  setError(handle->owner, "unsupported 64-bit integer VPI property", vpiNotice);
  return vpiUndefined;
}
