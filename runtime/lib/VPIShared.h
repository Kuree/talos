//===- VPIShared.h - Declarations the VPI files share -----------*- C++ -*-===//
//
// VPI.cpp is split into topic files (VPI<Topic>.cpp); the types, variables and
// functions that more than one of them uses are declared here, in namespace
// talos::runtime::vpi (alias vpi). A topic file defines the functions and
// variables it shares by their qualified name (vpi::name).
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_VPISHARED_H
#define TALOS_RUNTIME_LIB_VPISHARED_H

#include "RuntimeInternal.h"

#include "DesignBytecodeNets.h"
#include "ProcessContext.h"
#include "VPIExpressionValue.h"
#include "VPIInternal.h"
#include "VPIPackedCallbackValue.h"
#include "VPIStaticChangeTarget.h"
#include "VPIValueChange.h"
#include "VPIValueChangeQueue.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIAssertionExpressionSlots.h"
#include "talos/Reflection/VPIObjectModel.h"

// Native VPI startup finds tables in libraries already linked into the image.
// ELF provides a symbol size; Mach-O/PE use readable mapped memory bounds.
// WebAssembly links its design statically and has no dynamic startup modules.
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#define TALOS_RT_VPI_DYNAMIC_STARTUP 1
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#elif defined(__APPLE__)
#define TALOS_RT_VPI_DYNAMIC_STARTUP 1
#include <dlfcn.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#elif defined(_WIN32)
#define TALOS_RT_VPI_DYNAMIC_STARTUP 1
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <io.h>
#include <windows.h>
#endif

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif

// IEEE 1800-2023 38.36.3 cbSignal needs POSIX signal actions.
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#define TALOS_RT_VPI_SIGNALS 1
#include <signal.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define TALOS_VPI_EXPORT
#elif defined(__GNUC__) || defined(__clang__)
#define TALOS_VPI_EXPORT __attribute__((visibility("default")))
#else
#define TALOS_VPI_EXPORT
#endif

// Declares a shared thread_local constant-initialized (checked where it is
// defined): other files reach a trivially destructible one directly, not
// through the thread-local wrapper function a plain `extern thread_local`
// needs.
#if defined(__clang__)
#define TALOS_VPI_CONSTINIT [[clang::require_constant_initialization]]
#else
#define TALOS_VPI_CONSTINIT
#endif

namespace talos::runtime::vpi {

struct VPIState;
struct VPIValueChangeBinding;

struct VPIActiveSlot {
  std::atomic<VPIState *> state{nullptr};
};

enum class VPIHandleKind : uint8_t {
  Object,
  Iterator,
  Callback,
  ScheduledEvent,
  SystemTf,
  InterModPath,
  TimeQueue
};

enum class VPIObjectForm : uint8_t {
  Design,
  Indexed,
  Typespec,
  TypespecMember,
  Range,
  IntegralConstant,
  ClassObject,
  Thread,
  Frame,
  SnapshotValue,
  ContAssignBit,
  ValueChangeCallback
};

enum class VPISemanticIteratorKind : uint8_t {
  None,
  Ranges,
  TypespecMembers,
  Elements,
  FlatElements,
  LiveInterfaceElements,
  ObjectMembers,
  Indices
};

// A scanned mailbox value owns its data independently of the mailbox. Managed
// class references retain only a weak identity; strings are copied before the
// managed execution scope ends. Neither the iterator nor its values root SV
// objects (37.3.7/8 and 37.33 detail 4).
struct VPISnapshotValue {
  talos_rt_design_cursor_v1 semantic{};
  uint32_t exactType = vpiConstant;
  PLI_INT32 constType = vpiIntConst;
  PLI_INT32 opType = 0;
  std::string name;
  std::string tagName;
  const VPISnapshotValue *parent = nullptr;
  bool variableView = false;
  bool readable = true;
  bool sizeKnown = true;
  bool array = false;
  bool associative = false;
  bool indexExpression = false;
  bool unsignedIndex = false;
  bool tagged = false;
  int64_t activeMember = -1;
  int64_t arrayLeft = 0;
  int64_t arrayRight = -1;
  size_t parentOrdinal = 0;
  bool bitSelection = false;
  int64_t bitIndex = 0;
  // A flat snapshot arena owns children; these links never retain another node.
  std::vector<const VPISnapshotValue *> children;
  std::vector<const VPISnapshotValue *> indices;
  uint64_t bitWidth = 0;
  std::vector<uint64_t> value;
  std::vector<uint64_t> unknown;
  std::string string;
  bool isString = false;
  bool integral = false;
  talos_rt_object_v1 *object = nullptr;
  uint64_t identity = 0;
  uint64_t logicalProcess = 0;
};

struct VPIAssociativeSelection {
  uint32_t kind = 0;
  uint64_t width = 0;
  std::vector<uint8_t> identity;
  std::shared_ptr<const VPISnapshotValue> expression;
};

inline bool sameAssociativeSelection(
    const std::shared_ptr<const VPIAssociativeSelection> &a,
    const std::shared_ptr<const VPIAssociativeSelection> &b) {
  return (!a && !b) || (a && b && a->kind == b->kind && a->width == b->width &&
                        a->identity == b->identity);
}

struct VPISelectionStep {
  talos_rt_design_cursor_v1 physicalType{};
  talos_rt_design_cursor_v1 semanticType{};
  uint64_t bitOffset = 0;
  uint64_t bitWidth = 0;
  int64_t index = 0;
  uint32_t selectionOrdinal = 0;
  uint32_t exactVpiType = 0;
  talos_rt_design_cursor_v1 memberSemanticParent{};
  bool packed = false;
  bool arrayDimension = false;
  bool memberSelection = false;
  bool aggregateBoundary = false;
  bool suppressSemanticDimension = false;
  // Owned by the snapshot arena retained by the iterator use recipe.
  const VPISnapshotValue *snapshotIndex = nullptr;
  // This selection enters an element of the current managed container.
  // Following offsets are relative to that element's copied value plane.
  bool managedContainer = false;
  std::shared_ptr<const VPIAssociativeSelection> associativeKey{};
};

struct VPIConnectionTarget {
  talos_rt_design_cursor_v1 cursor{};
  uint32_t kind = 0;
  bool statement = false;
  uint64_t assignmentOffset = UINT64_MAX;
};

struct VPIInterModPathEndpoint {
  VPIObjectForm form = VPIObjectForm::Design;
  talos_rt_design_cursor_v1 cursor{};
  uint32_t exactVpiType = 0;
  uint32_t selectionRootType = 0;
  talos::reflection::VPIIndexedAccessKind selectionAccessKind =
      talos::reflection::VPIIndexedAccessKind::VariableElement;
  uint64_t selectionBitOffset = 0;
  PLI_INT32 allocationScheme = vpiOtherScheme;
  std::vector<VPISelectionStep> selectionSteps;
};

} // namespace talos::runtime::vpi

namespace vpi = talos::runtime::vpi;

struct __vpiHandle {
  vpi::VPIState *owner = nullptr;
  uintptr_t token = 0;
  vpi::VPIHandleKind kind = vpi::VPIHandleKind::Object;
  vpi::VPIObjectForm form = vpi::VPIObjectForm::Design;
  talos_rt_design_cursor_v1 cursor{};
  talos_rt_design_cursor_v1 matchOccurrence{};
  talos_rt_design_cursor_v1 semanticCursor{};
  uint32_t semanticEdge = 0;
  int64_t integralValue = 0;
  uint32_t exactVpiType = 0;
  bool statement = false;
  bool protectedObject = false;
  bool suppressSemanticAlias = false;
  // Source provenance only; semantic/base identity remains unchanged.
  bool originalTypeDefault = false;
  bool suppressSemanticDimension = false;
  // A range whose bounds follow a dynamic array's or queue's current size.
  bool liveArrayRange = false;
  // IEEE 1800-2023 37.29 detail 2 restricts value access based on the
  // traversal that produced a handle, not on the declaration's physical
  // owner.  Keep that provenance on the opaque handle itself so a direct
  // hierarchical lookup of a static class member remains usable.
  bool classDefinitionOrigin = false;
  // Weak receiver identity. IEEE 37.2.2 releases these handles when GC
  // reclaims the object; a VPI reference must not extend its lifetime.
  talos_rt_object_v1 *dynamicObject = nullptr;
  uint64_t dynamicIdentity = 0;
  // A process class reference is a scheduler token, never a managed pointer.
  // Finished and killed process objects retain their identity in tombstones.
  uint64_t logicalProcess = 0;
  uint64_t frameActivation = 0;
  uint64_t localDeclarationID = 0;
  // Source statements and expressions survive execution. This weak context
  // only selects automatic actuals during value and operand queries.
  uint64_t expressionFrameActivation = 0;
  // vpi_get_value of a fixed integral design object, resolved once: its
  // value policy, the source facts the conversion reads, and its state range
  // (IEEE 1800-2023 38.15). Design objects never move, so the resolution
  // holds for the handle's lifetime; every later read loads the bits.
  struct ValueReadCache {
    bool ready = false;
    // The general path found the handle ineligible; that never changes.
    bool uncacheable = false;
    bool isSigned = false;
    bool hasSemanticCursor = false;
    bool fourState = false;
    uint32_t exactType = 0;
    uint32_t semanticKind = 0;
    const talos::reflection::VPIValuePolicyDescriptor *policy = nullptr;
    talos_rt_design_cursor_v1 semanticCursor{};
    talos_rt_design_info_v1 info{};
    uint64_t stateOffset = 0;
    uint64_t stateWidth = 0;
  } valueRead;

  uint32_t selectionRootType = 0;
  talos::reflection::VPIIndexedAccessKind selectionAccessKind =
      talos::reflection::VPIIndexedAccessKind::VariableElement;
  uint64_t selectionBitOffset = 0;
  std::vector<vpi::VPISelectionStep> selectionSteps;
  bool hasInfo = false;
  talos_rt_design_info_v1 info{};
  // Callback iteration snapshots registrations because callbacks may remove
  // peers during dispatch. Immutable design iterators use cursors or relation
  // indices directly and never populate this vector.
  std::vector<talos_rt_design_cursor_v1> items;
  std::vector<vpi::VPIInterModPathEndpoint> interModPathEndpoints;
  std::vector<vpi::VPIConnectionTarget> connectionItems;
  bool connectionIterator = false;
  uint64_t assignmentOffset = 0;
  std::vector<uint64_t> timeQueueItems;
  std::vector<uint64_t> threadItems;
  std::vector<VPIFrameLocalBinding> localItems;
  bool localIterator = false;
  std::shared_ptr<const vpi::VPISnapshotValue> snapshot;
  std::vector<std::shared_ptr<const vpi::VPISnapshotValue>> snapshotItems;
  std::vector<vpi::VPISelectionStep> indexItems;
  // Paths keep declaration identity and indices; they never retain a container.
  std::vector<std::vector<vpi::VPISelectionStep>> liveArraySelections;
  // Preserve the selector passed to vpi_iterate(). Iterator storage may use
  // a normalized relation selector, but vpiIteratorType is the requested one.
  PLI_INT32 iteratorType = vpiUndefined;
  // Immutable design handles are persistent. Indexed handles inherit this
  // explicit provenance from their source, ready for future transient kinds.
  PLI_INT32 allocationScheme = vpiOtherScheme;
  bool callbackIterator = false;
  bool systemTfIterator = false;
  bool interModPathIterator = false;
  bool timeQueueIterator = false;
  bool threadIterator = false;
  bool snapshotIterator = false;
  bool snapshotBitIterator = false;
  bool designIterator = false;
  bool relationIterator = false;
  vpi::VPISemanticIteratorKind semanticIterator =
      vpi::VPISemanticIteratorKind::None;
  bool hasUse = false;
  bool useStatement = false;
  bool useSuppressSemanticAlias = false;
  bool useSuppressSemanticDimension = false;
  bool useClassDefinitionOrigin = false;
  bool useProtectedObject = false;
  uint32_t useType = 0;
  talos_rt_design_cursor_v1 useCursor{};
  vpi::VPIObjectForm useForm = vpi::VPIObjectForm::Design;
  talos_rt_design_cursor_v1 useSemanticCursor{};
  uint32_t useSemanticEdge = 0;
  int64_t useIntegralValue = 0;
  uint32_t useSelectionRootType = 0;
  talos::reflection::VPIIndexedAccessKind useSelectionAccessKind =
      talos::reflection::VPIIndexedAccessKind::VariableElement;
  uint64_t useSelectionBitOffset = 0;
  PLI_INT32 useAllocationScheme = vpiOtherScheme;
  std::vector<vpi::VPISelectionStep> useSelectionSteps;
  talos::reflection::VPIObjectSetID requestedTargets{};
  VPIRelationRange relationRange{};
  std::vector<VPIRelationRange> relationRanges;
  size_t relationRangeIndex = 0;
  std::set<std::string> seenClassMethods;
  talos_rt_design_cursor_v1 flatMemberCursor{};
  uint32_t flatMemberType = 0;
  uint64_t flatMemberNext = 0;
  uint64_t flatMemberCount = 0;
  size_t next = 0;
  std::string scratch;
  void *userData = nullptr;
  // Static callback metadata is resolved once per source handle. The owned
  // logical view survives release of that source handle while a watch lives.
  std::shared_ptr<vpi::VPIValueChangeBinding> changeBinding;
};

namespace talos::runtime::vpi {

bool decompileSnapshot(__vpiHandle *handle, const VPISnapshotValue &value,
                       std::string &result);

enum class VPIPhase : uint8_t {
  StartupRestricted,
  BeforeEndCompile,
  // compiletf routines run (IEEE 1800-2023 36.8.2), before cbEndOfCompile.
  CompilingSystemTasks,
  EndCompile,
  BeforeStartSimulation,
  StartSimulation,
  Running,
  EndSimulation,
  Ended
};

struct VPICallback {
  uint64_t id = 0;
  PLI_INT32 reason = 0;
  // The signal of a cbSignal callback.
  PLI_INT32 index = 0;
  PLI_INT32 (*routine)(p_cb_data) = nullptr;
  PLI_BYTE8 *userData = nullptr;
  s_vpi_time time{};
  long double ticksPerUnit = 1.0L;
  uint64_t dueTime = 0;
};

struct VPIRegisteredCallback : VPICallback {
  explicit VPIRegisteredCallback(const VPICallback &callback)
      : VPICallback(callback) {}
  uintptr_t primaryToken = 0;
  std::vector<uintptr_t> aliasTokens;
  bool ownsObservationDemand = false;
};

struct VPIValueChangeBinding {
  __vpiHandle object;
  uintptr_t exposedToken = 0;
  VPIStaticChangeTarget target;
};

struct VPIValueChangeRegistration {
  VPICallback callback;
  VPIStaticChangeTarget target;
  std::shared_ptr<VPIValueChangeBinding> binding;
  uintptr_t publicToken = 0;
  // Only cold callback iteration creates aliases. Removal reclaims them all;
  // the common primary-only register/remove path owns no vector allocation.
  std::vector<uintptr_t> aliasTokens;
  PLI_INT32 requestedFormat = 0;
};

struct VPIValueChangeRoot {
  uint64_t offset = 0, width = 0;
  // The watched span of the root, in bits relative to the root: the union
  // (min..max) of its registrations' selected ranges. It only grows while
  // registrations exist and resets with the last one. The snapshot, every
  // capture read and every publication cover the span only, never the whole
  // root: a watch on one element of a large unpacked array does not copy the
  // array.
  uint64_t spanStart = 0, spanEnd = 0;
  // A span of at most 64 bits keeps its snapshot inline.
  uint64_t value = 0, unknown = 0;
  // A wider span keeps it as publication planes: [old value][old unknown]
  // [new value][new unknown], (span width + 63) / 64 words each. The new
  // planes are the scratch the next capture reads into, so a capture
  // allocates nothing here (the queue's arena may grow when it publishes).
  // Freed with the last registration.
  std::vector<uint64_t> wide;
  uint32_t registrations = 0;
  std::vector<uint32_t> watchedRoots, watchedActors;
  bool resolvedNet = false;
  uint64_t ownerChecksAtAttach = 0;
  std::vector<std::unique_ptr<SignalSubscription>> subscriptions;
};

// The object of a put scheduled with a delay mode. IEEE 1800-2023 38.34
// removes scheduled events "on the object": vpiInertialDelay "All scheduled
// events on the object shall be removed before this event is scheduled",
// vpiTransportDelay "All events on the object scheduled for times later than
// this event shall be removed". An object is the exact bits a put writes:
// the declaration (or named event) and, for a selection, its bit range. Two
// handles to the same bits are the same object. Overlapping objects, such as
// a bit-select and its whole vector, are different objects: their events
// never remove each other, and each lands at its own time; the events due in
// one time slot land in the order they were scheduled, in the slot's NBA
// region (applyScheduledPuts).
struct VPIPutTarget {
  uint64_t storage = 0;
  uint64_t bitOffset = 0;
  uint64_t bitWidth = 0;
  bool selection = false;
  bool namedEvent = false;
  bool operator<(const VPIPutTarget &other) const {
    return std::tie(storage, bitOffset, bitWidth, selection, namedEvent) <
           std::tie(other.storage, other.bitOffset, other.bitWidth,
                    other.selection, other.namedEvent);
  }
};

// A vpi_put_value event scheduled with a delay mode: the value decoded when
// it was scheduled, and what the vpiNoDelay write of that value needs when
// it lands. The application may release its object handle meanwhile.
struct VPIScheduledPut {
  uint64_t dueTime = 0;
  // Whether the put holds the observation demand while it is pending (see
  // scheduledPutNeedsLease).
  bool leased = true;
  VPIPutTarget target;
  __vpiHandle object;
  talos_rt_design_cursor_v1 storage{};
  talos_rt_design_info_v1 info{};
  std::vector<uint64_t> value, unknown;
  std::optional<std::string> stringValue;
};

struct VPISystemTf {
  uint64_t id = 0;
  PLI_INT32 type = 0;
  PLI_INT32 sysfunctype = 0;
  std::string name;
  PLI_INT32 (*calltf)(PLI_BYTE8 *) = nullptr;
  PLI_INT32 (*compiletf)(PLI_BYTE8 *) = nullptr;
  PLI_INT32 (*sizetf)(PLI_BYTE8 *) = nullptr;
  PLI_BYTE8 *userData = nullptr;
};

// IEEE 1800-2023 36.9.1: a user-defined system task call site, bound to its
// registration at the end of compile.
struct VPIUserTaskSite {
  const VPISystemTf *registration = nullptr;
  talos_rt_design_cursor_v1 cursor{};
  bool isStatement = false;
  // 38.14, 38.33: user data belongs to the call, across its executions.
  void *userData = nullptr;
};

struct VPIFrameReference {
  // Zero is the existing owned-automatic binding; aliases use ArgumentRef's
  // state/class/path discriminator plus one. Managed owners remain weak.
  uint32_t kind = 0;
  uint64_t payload = 0;
  talos_rt_object_v1 *owner = nullptr;
  uint64_t identity = 0;
  bool operator==(const VPIFrameReference &other) const {
    return kind == other.kind && payload == other.payload &&
           owner == other.owner && identity == other.identity;
  }
};

struct VPIFrameActivation {
  uint64_t id = 0;
  uint64_t parent = 0;
  uint64_t logicalProcess = 0;
  uint64_t codeUnit = 0;
  uint64_t lexicalCodeUnit = 0;
  talos_rt_design_cursor_v1 origin{};
  talos_rt_design_cursor_v1 statement{};
  bool originIsStatement = false;
  talos_rt_design_cursor_v1 lexicalScope{};
  std::unordered_map<uint64_t, VPIFrameReference> localReferences;
  bool statementUnavailable = false;
};

enum class VPIFrameCallPhase { Prepared, Entered, Completed, Cancelled };
struct VPIFrameCall {
  uint64_t ticket, originID, parent;
  uint32_t originKind = TALOS_RT_VPI_FRAME_CALL;
  uint64_t callee = 0;
  VPIFrameCallPhase phase = VPIFrameCallPhase::Prepared;
};

struct VPIExportDispatch {
  uint64_t token, codeUnit, scope, process, frameDepth, hostExecutor;
  bool isTask;
  // VPI calls and callbacks suspended below this HDL activation (35.7).
  uint32_t callDepth, callbackDepth;
  uint64_t ticket = 0;
  uint64_t executor = 0;
};

struct VPIExportExecutor {
  uint64_t source, baseDepth, exportToken;
};

// Live handles by token. Every VPI routine resolves its handle arguments
// here, so findHandle goes through a small direct-mapped cache of recent
// tokens (tokens are sequential, so recent ones rarely collide). Every
// mutation goes through this class and keeps the cache consistent. Callback
// removal erases primary and iterator handles, so generic lookups need no
// callback-pool validity probe.
class VPIHandleTable {
public:
  using Map = std::unordered_map<uintptr_t, std::unique_ptr<__vpiHandle>>;
  // Constant iterators: replacing or resetting a stored handle in place would
  // bypass the cache, so callers can only erase through this class.
  using iterator = Map::const_iterator;

  iterator begin() const { return map.cbegin(); }
  iterator end() const { return map.cend(); }
  iterator find(uintptr_t token) const { return map.find(token); }
  template <typename Value>
  std::pair<iterator, bool> try_emplace(uintptr_t token, Value &&value) {
    auto [entry, inserted] = map.try_emplace(token, std::forward<Value>(value));
    return {entry, inserted};
  }
  size_t erase(uintptr_t token) {
    forget(token);
    return map.erase(token);
  }
  iterator erase(iterator entry) {
    forget(entry->first);
    return map.erase(entry);
  }
  // The live handle of `token`, or null.
  __vpiHandle *lookup(uintptr_t token) {
    Slot &slot = recent[token % recent.size()];
    if (slot.token == token && token != 0)
      return slot.handle;
    auto found = map.find(token);
    if (found == map.end())
      return nullptr;
    slot = {token, found->second.get()};
    return slot.handle;
  }
  Map::node_type takeCallbackNode() {
    if (callbackNodes.empty())
      return {};
    auto node = std::move(callbackNodes.back());
    callbackNodes.pop_back();
    return node;
  }
  bool insertCallbackNode(Map::node_type node) {
    return map.insert(std::move(node)).inserted;
  }
  void recycleCallback(uintptr_t token) {
    auto found = map.find(token);
    if (found == map.end())
      return;
    assert(found->second->kind == VPIHandleKind::Callback);
    // Callback-only handles carry no design binding. Reset client-visible
    // per-handle data before the node gets a fresh, globally unique token.
    found->second->scratch.clear();
    found->second->userData = nullptr;
    bool keep = callbackNodes.size() < 256;
    if (keep) {
      TALOS_RT_TRY { callbackNodes.reserve(256); }
      TALOS_RT_CATCH_ALL { keep = false; }
    }
    forget(token);
    if (keep)
      callbackNodes.push_back(map.extract(found));
    else
      map.erase(found);
  }

private:
  void forget(uintptr_t token) {
    Slot &slot = recent[token % recent.size()];
    if (slot.token == token)
      slot = {};
  }
  struct Slot {
    uintptr_t token = 0;
    __vpiHandle *handle = nullptr;
  };
  std::array<Slot, 64> recent{};
  Map map;
  std::vector<Map::node_type> callbackNodes;
};

// Cross-thread VPI (docs/vpi.md): each simulation with VPI in this process,
// for a thread with none of its own (claimWaitingState). A VPIState joins when
// it is made and, as its last field, leaves before any other field is
// destroyed.
class VPILiveState {
public:
  explicit VPILiveState(VPIState *state);
  ~VPILiveState();
  VPILiveState(const VPILiveState &) = delete;
  VPILiveState &operator=(const VPILiveState &) = delete;

  VPIState *const state;
  VPILiveState *previous = nullptr;
  VPILiveState *next = nullptr;
};

struct VPITimingLimitBanks {
  std::array<std::array<int64_t, 3>, 3> ticks{};
  unsigned active = 0;
  unsigned available = 0;
};

struct VPIState {
  talos_rt_context *context = nullptr;
  std::optional<int32_t> moduleTimePrecision;
  // Keep the simulation thread's binding slot alive even if that thread exits
  // before another thread destroys the context.
  std::shared_ptr<VPIActiveSlot> ownerSlot;
  VPIHandleTable handles;
  std::string errorMessage;
  std::string errorCode;
  int errorLevel = 0;
  bool unsupportedStartup = false;
  VPIPhase phase = VPIPhase::StartupRestricted;
  uint64_t nextCallbackId = 1;
  // Registered cbError and cbPLIError callbacks (38.36.3), and whether either
  // is being delivered (an error inside such a callback does not recurse).
  uint32_t runTimeErrorCallbacks = 0;
  uint32_t pliErrorCallbacks = 0;
  bool deliveringErrorCallbacks = false;
  // Registered cbInteractiveScopeChange callbacks: $scope looks its scope up
  // only for them, through announceInteractiveScope (set at startup), and a
  // scope change made during their delivery delivers none.
  uint32_t scopeChangeCallbacks = 0;
  void (*announceInteractiveScope)(VPIState *, const std::string &) noexcept =
      nullptr;
  bool deliveringScopeChange = false;
  // vpi_control(vpiReset) runs $reset "upon return of the application
  // routine" (IEEE 1800-2023 38.4): the outermost callback it is called from,
  // or else the imported task or function, whose process the termination
  // latch ends when it returns. resetStarting marks cbStartOfReset delivery.
  struct PendingReset {
    PLI_INT32 value = 0;
    bool interactive = false;
    bool fromCallback = false;
  };
  std::optional<PendingReset> pendingReset;
  bool pendingClientReturn = false;
  bool eventCallbackDemand = false;
  bool resetStarting = false;
  // $stop delivers cbEnterInteractive and cbExitInteractive once the
  // scheduler stops; interactive while they are delivered.
  bool interactivePending = false;
  bool interactive = false;
#if TALOS_RT_VPI_SIGNALS
  // cbSignal callbacks per signal, and the action each signal had before the
  // first of them, restored when the last goes (38.36.3).
  struct SignalWatch {
    uint32_t callbacks = 0;
    struct sigaction previous {};
  };
  std::array<SignalWatch, 65> signalWatches{};
  uint32_t watchedSignals = 0;
#endif
  uint64_t nextSystemTfId = 1;
  uint32_t callbackDepth = 0;
  uint32_t callDepth = 0;
  uint64_t lastClassCollection = 0;
  bool hasDynamicHandles = false;
  bool hasThreadHandles = false;
  bool hasFrameHandles = false;
  uint64_t nextFrameActivation = 1;
  uint64_t nextCallTicket = 1;
  uint64_t nextExportToken = 1;
  std::vector<VPIExportDispatch> exports;
  std::unordered_map<uint64_t, VPIExportExecutor> exportExecutors;
  // Scalar ancestry survives the dispatch: a forked child may outlive its
  // internal export executor. These IDs neither root objects nor extend the
  // source thread's lifetime.
  std::unordered_map<uint64_t, uint64_t> threadSources;
  uint64_t frameGeneration = 0;
  uint64_t lastPrunedFrameGeneration = 0;
  // Code-unit metadata is immutable. Resolve each distinct executable owner
  // once, rather than scanning the design inventory on every activation.
  std::unordered_map<uint64_t, std::pair<uint64_t, talos_rt_design_cursor_v1>>
      frameLexicalOwners;
  std::unordered_map<uint64_t, VPIFrameActivation> frames;
  std::unordered_map<uint64_t, std::vector<uint64_t>> frameStacks;
  std::unordered_map<uint64_t, std::vector<VPIFrameCall>> frameCalls;

  // Overrides exist only for objects changed by a VPI client; only
  // vpi_get_delays and vpi_put_delays read them (evaluations read the delay
  // cells). A dedicated mutex publishes an entire pair (and its alternatives)
  // together.
  std::mutex timingLimitsMutex;
  std::unordered_map<uint64_t, VPITimingLimitBanks> timingLimitOverrides;
  std::unordered_map<uint64_t, VPITimingLimitBanks> primitiveDelayOverrides;

  uint64_t runtimeObserverCallbacks = 0;
  std::unordered_map<uint64_t, VPIRegisteredCallback> callbacks;
  talos::runtime::VPIValueChangeQueue<VPIValueChangeRegistration> valueChanges;
  std::unordered_map<uint64_t, std::unique_ptr<VPIValueChangeRoot>>
      valueChangeRoots;
  bool valueChangeFencePending = false;
  bool collectingValueChanges = false;
  s_vpi_value callbackValueScratch{};
  std::vector<uint64_t> callbackOrder;
  // Scheduled time, start/next callbacks before after-delay, then registration
  // order.
  std::set<std::tuple<uint64_t, bool, uint64_t>> timeCallbacks;
  // These callbacks wait for the next existing time slot without creating one.
  std::set<std::pair<uint64_t, uint64_t>> nextTimeCallbacks;
  PLI_INT32 activeTimeReason = 0;
  // Synchronization callbacks by (due time, stage, callback ID); see
  // syncCallbackStage.
  std::set<std::tuple<uint64_t, uint32_t, uint64_t>> syncCallbacks;
  std::unordered_map<uint64_t, VPISystemTf> systemTfs;
  std::vector<uint64_t> systemTfOrder;
  // User-defined system task call sites indexed by their dense slot, and the
  // slots ordered by call-site cursor.
  std::vector<VPIUserTaskSite> userTasks;
  std::vector<uint32_t> userTasksByCursor;
  // The slot whose compiletf or calltf is running (37.42 detail 3).
  uint32_t activeUserTask = UINT32_MAX;
  struct CompiletfTermination {
    PLI_INT32 operation;
    uint32_t diagnostic;
  };
  std::optional<CompiletfTermination> compiletfTermination;
  // IEEE temporary results are invalidated by the next routine call of the
  // same family, irrespective of which object handle was used.
  std::string propertyStringScratch;
  std::string valueStringScratch;
  std::string fileNameScratch;
  std::vector<s_vpi_vecval> vectorScratch;
  std::vector<s_vpi_strengthval> strengthScratch;
  s_vpi_time timeScratch{};
  std::vector<std::string> vlogArgumentScratch;
  std::vector<PLI_BYTE8 *> vlogArgumentPointers;
  std::vector<PLI_INT32> arrayIntegerScratch;
  std::vector<PLI_INT16> arrayShortIntScratch;
  std::vector<PLI_INT64> arrayLongIntScratch;
  std::vector<PLI_BYTE8> arrayRawScratch;
  std::vector<s_vpi_vecval> arrayVectorScratch;
  std::vector<s_vpi_time> arrayTimeScratch;
  std::vector<double> arrayRealScratch;
  std::vector<float> arrayShortRealScratch;
  // Private design-read planes are reusable across ordinary snapshot queries.
  // Unlike returned value buffers these never escape the active VPI call.
  std::vector<uint64_t> readValueScratch;
  std::vector<uint64_t> readUnknownScratch;
  // Decoded vpi_put_value operands, one pair per active write. Callbacks and
  // DPI never write again inside a write; only a deposit made outside the
  // scheduler runs HDL (and so cbError) inside one. The pool gives each nested
  // write its own pair, at any depth.
  std::deque<std::pair<std::vector<uint64_t>, std::vector<uint64_t>>>
      writeValueScratch;
  size_t writeValueScratchInUse = 0;
  // Puts scheduled with a delay mode (IEEE 1800-2023 38.34) by event ID; by
  // (due time, ID); and by (object, due time, ID). See applyScheduledPuts.
  // An event ID comes from nextCallbackId, so it orders the event against the
  // callbacks registered before and after it. Kept last so that no earlier
  // field moved.
  std::map<uint64_t, VPIScheduledPut> scheduledPuts;
  std::set<std::pair<uint64_t, uint64_t>> scheduledPutQueue;
  std::set<std::tuple<VPIPutTarget, uint64_t, uint64_t>> scheduledPutTargets;
  // The pending puts that hold the observation demand, and whether the demand
  // is held for them (updateScheduledPutDemand).
  size_t leasedScheduledPuts = 0;
  bool scheduledPutDemand = false;
  // Lands the due puts (applyScheduledPuts). Set by the first scheduled put,
  // so the scheduler's synchronization point links the VPI write path only
  // into an executable that calls vpi_put_value; a design without dynamic
  // objects then links no managed-object routines
  // (test/Build/dynamic-scan-link-*.test).
  talos_rt_status (*landScheduledPuts)(VPIState *, uint64_t) = nullptr;
  // Cross-thread VPI (docs/vpi.md): the application callbacks (38.36) running
  // (ApplicationCallback), read by other threads (claimWaitingState); whether
  // another thread acts for the simulation (ActingThread); and the context
  // lock tag of the simulation thread, the only holder an acting thread takes
  // the context's locks over from.
  std::atomic<uint32_t> applicationCallbacks{0};
  std::atomic<bool> acting{false};
  const void *simulationThread = nullptr;
  VPILiveState live{this};
  // The roots on which a first native value-change watch was registered in
  // the time slot watchHandoffTime from code that may run beneath generated
  // code (not at a region boundary, see callbackAtRegionBoundary). That
  // generated code may hold NBA updates of such a root that it staged before
  // the root's writers began to publish. Its coordinator then commits them
  // through its publishing barrier (talos_rt_context::vpiNBACapture), which
  // captures each such root's change after each update it commits
  // (talos_rt_v1_vpi_capture_nba_commit).
  std::vector<uint64_t> watchHandoffRoots;
  uint64_t watchHandoffTime = 0;
  // Tests only (TALOS_RT_VERIFY_SHARED_PUTS): whether puts are noted, the
  // values they gave to variables no generated code writes, by state offset,
  // and the check of the shared image, set by the first put
  // (verifySharedPuts).
  bool noteSharedPuts = false;
  std::map<uint64_t, std::vector<uint64_t>> sharedPuts;
  void (*verifySharedPuts)(VPIState *) = nullptr;
};

bool deliverValueChanges(VPIState *state, bool applicationReturned);
/// These callbacks run at writable region boundaries. Talos uses Post-NBA
/// for ReadWrite and Pre-Postponed for end-of-time. A Pre-Active timer
/// can still have a generated periodic edge reserved beneath it. Region
/// membership alone says nothing about observation leases (IEEE 1800-2023
/// Table 4-1, 38.36.2, lrm-2023.txt:4026-4038,74354-74363,74377-74380).
enum class CallbackBoundary { None, PreActive, Settled };
CallbackBoundary callbackBoundary(const VPIState *state);

void shutdownValueChangeCallbacks(VPIState *state);

// Share the existing cold reset/signal gates. Ordinary timer callbacks with
// neither pending client effects nor signal watches retain one empty check.
inline void refreshCallbackIngress(VPIState *state) {
  const bool changes = state->valueChanges.pendingCount() != 0;
  state->pendingClientReturn = changes || state->pendingReset.has_value();
  state->eventCallbackDemand = changes;
#if TALOS_RT_VPI_SIGNALS
  state->eventCallbackDemand |= state->watchedSignals != 0;
#endif
}

extern thread_local std::shared_ptr<VPIActiveSlot> activeSlotOwner;
extern thread_local VPIActiveSlot *activeSlot TALOS_VPI_CONSTINIT;
extern thread_local VPIState *actingState TALOS_VPI_CONSTINIT;

inline VPIState *boundState() {
  return activeSlot ? activeSlot->state.load(std::memory_order_acquire)
                    : nullptr;
}

inline VPIState *currentState() {
  VPIState *state = boundState();
  return state ? state : actingState;
}

/// An application callback running; until it returns, another thread may act
/// for the simulation (claimWaitingState).
class ApplicationCallback {
public:
  /// `ofCall`: the active process calls the routine with a system task or
  /// function. It then writes for the process, like any function that a block
  /// calls (IEEE 1800-2023 9.2.2.2.1, 36.8.3).
  explicit ApplicationCallback(VPIState *state, bool ofCall = false)
      : state(state), outerProcess(state->context->clientCallbackProcess),
        updatingProcess(state->context->updatingLogicalProcessToken) {
    talos_rt_context *context = state->context;
    if (!ofCall)
      context->clientCallbackProcess = context->activeLogicalProcessToken;
    context->updatingLogicalProcessToken = 0;
    ++context->hiddenChanges;
    state->applicationCallbacks.store(
        state->applicationCallbacks.load(std::memory_order_relaxed) + 1,
        std::memory_order_release);
  }
  ~ApplicationCallback() {
    state->context->clientCallbackProcess = outerProcess;
    state->context->updatingLogicalProcessToken = updatingProcess;
    state->applicationCallbacks.store(
        state->applicationCallbacks.load(std::memory_order_relaxed) - 1,
        std::memory_order_release);
  }
  ApplicationCallback(const ApplicationCallback &) = delete;
  ApplicationCallback &operator=(const ApplicationCallback &) = delete;

private:
  VPIState *state;
  uint64_t outerProcess;
  uint64_t updatingProcess;
};

/// One VPI call made by a thread acting for a waiting simulation it has
/// claimed (claimWaitingState). The simulation thread may hold the context's
/// locks while it waits in the callback (a time callback holds both, a
/// lifecycle callback the transaction lock only), so the acting thread takes
/// over those it holds (lendToCurrentThread), hands them back when the call
/// returns, and then releases the claim. Runtime paths the call reaches see
/// the simulation as this thread's own (currentState).
class ActingThread {
public:
  explicit ActingThread(VPIState *state)
      : state(state),
        transactionHolder(state->context->transactionMutex.lendToCurrentThread(
            state->simulationThread)),
        mutexHolder(state->context->mutex.lendToCurrentThread(
            state->simulationThread)) {
    actingState = state;
  }
  ~ActingThread() {
    actingState = nullptr;
    state->context->mutex.returnTo(mutexHolder);
    state->context->transactionMutex.returnTo(transactionHolder);
    state->acting.store(false, std::memory_order_release);
  }
  ActingThread(const ActingThread &) = delete;
  ActingThread &operator=(const ActingThread &) = delete;

private:
  VPIState *state;
  const void *transactionHolder;
  const void *mutexHolder;
};

inline void clearActiveState(VPIState *state) {
  if (!state || !state->ownerSlot)
    return;
  VPIState *expected = state;
  state->ownerSlot->state.compare_exchange_strong(
      expected, nullptr, std::memory_order_acq_rel, std::memory_order_acquire);
}

class ActiveStateGuard {
public:
  explicit ActiveStateGuard(VPIState *state) : state(state) {}
  ~ActiveStateGuard() { clearActiveState(state); }
  void release() { state = nullptr; }

private:
  VPIState *state;
};

#if defined(TALOS_RT_VPI_DYNAMIC_STARTUP)
struct DynamicModuleCloser {
  void operator()(void *module) const noexcept {
#if defined(_WIN32)
    (void)FreeLibrary(static_cast<HMODULE>(module));
#else
    (void)dlclose(module);
#endif
  }
};

#endif

void setError(VPIState *state, const char *message, int level = vpiError,
              const char *code = "TALOS_VPI");

bool isSystemTfName(std::string_view name) noexcept;

inline bool isSystemFuncType(int32_t type) noexcept {
  return type >= vpiIntFunc && type <= vpiSizedSignedFunc;
}

inline bool dynamicHandleIsLive(const __vpiHandle &handle,
                                talos_rt_gc_lane_v1 *lane) {
  ManagedObjectLease lease;
  return talos_rt_managed_object_acquire(lane, handle.dynamicObject,
                                         TALOS_RT_MANAGED_INVALID,
                                         &lease) == TALOS_RT_OK &&
         talos_rt_v1_object_id(handle.dynamicObject) == handle.dynamicIdentity;
}

uint64_t sourceThread(VPIState *state, uint64_t executor);

inline bool threadIsLive(VPIState *state, uint64_t logicalProcess) {
  logicalProcess = sourceThread(state, logicalProcess);
  talos_rt_process_state status{};
  return talos_rt_v1_process_status(state->context, logicalProcess, &status) ==
             TALOS_RT_OK &&
         status != TALOS_RT_PROCESS_FINISHED &&
         status != TALOS_RT_PROCESS_KILLED;
}

uint64_t topFrame(VPIState *state, uint64_t logicalProcess);

void deliverErrorCallbacks(VPIState *state, PLI_INT32 reason) noexcept;

class VPICallScope {
public:
  VPICallScope();
  ~VPICallScope() {
    if (state && currentState() == state) {
      // IEEE 1800-2023 38.36.3: an error in a PLI call delivers cbPLIError
      // once the application's outermost VPI call returns.
      if (--state->callDepth == 0 && state->errorLevel >= vpiError &&
          state->pliErrorCallbacks != 0 && !state->deliveringErrorCallbacks)
        deliverErrorCallbacks(state, cbPLIError);
    }
  }
  VPICallScope(const VPICallScope &) = delete;
  VPICallScope &operator=(const VPICallScope &) = delete;

private:
  VPIState *state;
  // Destroyed after the destructor's body, which may still deliver cbPLIError.
  std::optional<ActingThread> acting;
};

VPIState *requireState();

// The simulation data structure is still being built during compiletf
// (IEEE 1800-2023 38.37.1, lines 74603–74609). Reject writes to that structure.
inline bool rejectCompiletfMutation(VPIState *state, const char *message) {
  if (!state || state->phase != VPIPhase::CompilingSystemTasks)
    return false;
  setError(state, message);
  return true;
}

__vpiHandle *findHandle(vpiHandle opaque);

__vpiHandle *validate(vpiHandle opaque,
                      VPIHandleKind kind = VPIHandleKind::Object);

vpiHandle keepHandle(VPIState *state, std::unique_ptr<__vpiHandle> handle);

vpiHandle makeThreadHandle(VPIState *state, uint64_t logicalProcess);

vpiHandle makeFrameHandle(VPIState *state, uint64_t activation);

vpiHandle threadParent(__vpiHandle *source);

// Separators inside an escaped identifier are part of the identifier (23.6).
inline size_t hierarchySeparator(std::string_view path) {
  size_t first = 0;
  if (!path.empty() && path.front() == '\\') {
    first = path.find_first_of(" \t\r\n\f\v");
    if (first == std::string_view::npos)
      return first;
  }
  for (size_t i = first; i < path.size(); ++i)
    if (path[i] == '.' ||
        (path[i] == ':' && i + 1 < path.size() && path[i + 1] == ':'))
      return i;
  return std::string_view::npos;
}

bool lookup(VPIState *state, const std::string &name,
            talos_rt_design_cursor_v1 &cursor, size_t *statementStart,
            bool *protectedParent);

bool fixedProtectionFor(VPIState *state, talos_rt_design_cursor_v1 cursor,
                        bool &isProtected);

bool protectedNameIntermediate(VPIState *state, const std::string &name,
                               size_t stop = std::string_view::npos);

vpiHandle makeHandle(VPIState *state, talos_rt_design_cursor_v1 cursor,
                     uint32_t exactVpiType = 0, bool statement = false,
                     bool classDefinitionOrigin = false,
                     bool inheritedProtection = false);

void inheritExpressionContext(__vpiHandle &target, const __vpiHandle &source);

vpiHandle makeRelatedHandle(__vpiHandle *source,
                            talos_rt_design_cursor_v1 target,
                            uint32_t targetType, bool statement = false);

inline uint32_t semanticTypespecKind(VPIState *state,
                                     talos_rt_design_cursor_v1 semanticCursor) {
  talos_rt_design_semantic_type_info_v1 info{};
  if (!state || talos_rt_cached_design_semantic_type_info(
                    state->context, semanticCursor, &info) != TALOS_RT_OK)
    return 0;
  return info.public_vpi_kind;
}

// A terminal packed selection and the element of a direct bit/logic vector
// have an unsigned one-bit type. This is a view of the immutable type graph;
// the enclosing integer, enum, aggregate, and typedef identities do not become
// identities of the selected bit.
inline void
projectScalarBitTypespec(talos_rt_design_semantic_type_info_v1 &info) {
  const bool fourState =
      (info.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0;
  info = {};
  info.kind =
      fourState ? TALOS_RT_DESIGN_SEMANTIC_LOGIC : TALOS_RT_DESIGN_SEMANTIC_BIT;
  info.flags = fourState ? TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE : 0;
  info.public_vpi_kind = fourState ? vpiLogicTypespec : vpiBitTypespec;
  info.bit_width = 1;
}

vpiHandle makeTypespecHandle(VPIState *state, talos_rt_design_cursor_v1 base,
                             talos_rt_design_cursor_v1 semanticCursor,
                             bool honorAlias = true,
                             bool suppressDimension = false,
                             bool originalDefault = false);

vpiHandle makeSemanticObjectHandle(VPIState *state, VPIObjectForm form,
                                   talos_rt_design_cursor_v1 base,
                                   talos_rt_design_cursor_v1 semanticCursor,
                                   uint32_t semanticEdge, uint32_t exactType,
                                   int64_t integralValue = 0);

vpiHandle makeCallbackHandle(VPIState *state, uint64_t id, bool alias = false);

vpiHandle makeValueChangeCallbackHandle(VPIState *state, uint64_t callbackId,
                                        bool alias = false);

vpiHandle makeSystemTfHandle(VPIState *state, uint64_t systemTfId);

vpiHandle
makeInterModPathHandle(VPIState *state,
                       const std::vector<VPIInterModPathEndpoint> &endpoints);

vpiHandle makeTimeQueueHandle(VPIState *state, uint64_t scheduledTime);

inline VPICallback *findCallback(__vpiHandle *handle) {
  if (!handle || handle->kind != VPIHandleKind::Callback)
    return nullptr;
  if (handle->form == VPIObjectForm::ValueChangeCallback) {
    auto *record = handle->owner->valueChanges.find(handle->cursor.offset);
    if (!record)
      setError(handle->owner, "VPI callback registration no longer exists");
    return record ? &record->callback : nullptr;
  }
  auto found = handle->owner->callbacks.find(handle->cursor.offset);
  if (found == handle->owner->callbacks.end()) {
    setError(handle->owner, "VPI callback registration no longer exists");
    return nullptr;
  }
  return &found->second;
}

inline VPISystemTf *findSystemTf(__vpiHandle *handle) {
  if (!handle || handle->kind != VPIHandleKind::SystemTf)
    return nullptr;
  auto found = handle->owner->systemTfs.find(handle->cursor.offset);
  return found == handle->owner->systemTfs.end() ? nullptr : &found->second;
}

inline bool isLifecycleReason(PLI_INT32 reason) {
  return reason == cbEndOfCompile || reason == cbStartOfSimulation ||
         reason == cbEndOfSimulation;
}

inline bool observesRunningState(const VPIState *state, PLI_INT32 reason) {
  // Keep the complete live-observation classification here so enabling
  // statement, value, or synchronization registration cannot accidentally
  // bypass the Tier-1 lease. Lifecycle callbacks run only at cold phase
  // boundaries and never observe an executing scheduler.
  switch (reason) {
  case cbReadWriteSynch:
  case cbAtEndOfSimTime:
  case cbReadOnlySynch:
    // These run where the runtime scheduler already holds the time slot:
    // generated code has handed it back once the slot's NBA updates and the
    // work they woke are done. They run in Post-NBA (cbReadWriteSynch here,
    // see syncCallbackStage), Pre-Postponed (cbAtEndOfSimTime) and Postponed
    // (cbReadOnlySynch) (IEEE 1800-2023 Table 4-1, 4.4.3.4, 4.4.3.9,
    // 4.4.3.10). Their reads use the canonical or generated state planes
    // exactly as a cbAfterDelay callback's reads do, and a write from them
    // takes the external-write path a cbAfterDelay write takes. So they take
    // no lease. Their deadlines join the ordinary calendar.
    return false;
  case cbValueChange:
    // A value subscription guards its producers where the executable
    // publishes its watched writers.
    return !state->context->execution ||
           !(state->context->execution->flags &
             TALOS_RT_EXECUTION_VPI_PUBLISHING_WRITERS);
  case cbNBASynch:
    // cbNBASynch runs "immediately before the nonblocking assignment events
    // are processed" (38.36.2), in Pre-NBA (4.4.3.3). Generated code runs a
    // slot's NBA region itself, so only the lease makes the runtime run the
    // slot region by region and reach that point.
  case cbStmt:
  case cbAtStartOfSimTime:
    return true;
  case cbNextSimTime:
    // It "shall occur before execution of events in the next event queue"
    // (38.36.2, lrm-2023.txt:74377), so it observes nothing of the slot it is
    // registered in and nothing holds up that slot. Entering the next slot
    // makes it a callback due now (talos_rt_vpi_enter_time_slot_unlocked),
    // which runs in Pre-Active (Table 4-1) like one of cbAfterDelay. Every
    // slot of the runtime scheduler and of a shared clock loop has that
    // entry; the exclusive loop, whose slots have none, stops at its next
    // edge for it (preparePeriodicClock).
  default:
    return false;
  }
}

#if TALOS_RT_VPI_SIGNALS

extern "C" void talosVPISignalHandler(int signal);

#endif

// Every callback returns through this fence, including on hosts without
// POSIX signal callbacks (WebAssembly and Windows).
void runPendingClientReturn(VPIState *state) noexcept;
#if defined(__GNUC__) || defined(__clang__)
__attribute__((always_inline))
#elif defined(_MSC_VER)
__forceinline
#endif
inline void runPendingReset(VPIState *state) noexcept {
  if (state->pendingClientReturn)
    runPendingClientReturn(state);
}

#if TALOS_RT_VPI_SIGNALS

/// Puts back (or reinstalls) the actions of every watched signal, around a
/// $reset that runs the executable again: exec would turn the handler into
/// the default action and lose an inherited "ignore" (D.8).
inline void setWatchedSignalActions(VPIState *state, bool watching) {
  for (int signal = 1; signal <= 64; ++signal) {
    VPIState::SignalWatch &watch = state->signalWatches[signal];
    if (watch.callbacks == 0)
      continue;
    if (!watching) {
      (void)sigaction(signal, &watch.previous, nullptr);
      continue;
    }
    struct sigaction action {};
    action.sa_handler = talosVPISignalHandler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    (void)sigaction(signal, &action, nullptr);
  }
}

void unwatchSignal(VPIState *state, int signal);

talos_rt_status deliverPendingSignals(VPIState *state);

#endif

/// The earliest synchronization point: a synchronization callback, or a
/// scheduled put, which lands where the Pre-NBA callbacks run (see
/// applyScheduledPuts).
inline void refreshSyncCallbackDeadline(VPIState *state) {
  std::optional<uint64_t> next;
  if (!state->syncCallbacks.empty())
    next = std::get<0>(*state->syncCallbacks.begin());
  if (!state->scheduledPutQueue.empty() &&
      (!next || state->scheduledPutQueue.begin()->first < *next))
    next = state->scheduledPutQueue.begin()->first;
  state->context->nextVPISyncCallback = next;
  refreshHandoffHook(state->context);
}

inline void acquireObservationDemand(VPIState *state, PLI_INT32 reason) {
  if (!state || !observesRunningState(state, reason))
    return;
  if (++state->runtimeObserverCallbacks != 1)
    return;
  ContextMutexLock lock(state->context);
  talos_rt_aot_observation_demand_changed_unlocked(state->context, true);
}

void releaseObservationDemand(VPIState *state, PLI_INT32 reason);

void performPendingReset(VPIState *state) noexcept;

/// A reset requested from a callback runs once the outermost callback
/// returns; one requested from an imported task or function waits for the
/// scheduler (talos_rt_vpi_termination_reached), even if a callback that the
/// same call triggered returns first.
inline void runPendingClientReturn(VPIState *state) noexcept {
  // This is already the simulator's application-return fence. A put's API
  // scope is still active during nested cbPLIError delivery and cannot drain.
  if (state->valueChanges.pendingCount() && state->callbackDepth == 1 &&
      state->callDepth == 0 && !activeDpiCall) {
    --state->callbackDepth;
    (void)deliverValueChanges(state, true);
    ++state->callbackDepth;
  }
  if (state->pendingReset && state->pendingReset->fromCallback &&
      state->callbackDepth == 1)
    performPendingReset(state);
}

talos_rt_status dispatchLifecycle(VPIState *state, PLI_INT32 reason,
                                  vpiHandle object = nullptr);

talos_rt_status dispatchOutsideCall(VPIState *state, PLI_INT32 reason,
                                    vpiHandle object = nullptr) noexcept;

/// D.8 and 20.2 in a batch run: interactive mode is entered and left at once.
/// A $stop during that delivery does not enter it again.
inline void deliverInteractive(VPIState *state) noexcept {
  state->interactive = true;
  (void)dispatchOutsideCall(state, cbEnterInteractive);
  (void)dispatchOutsideCall(state, cbExitInteractive);
  state->interactive = false;
}

bool infoFor(__vpiHandle *handle, talos_rt_design_info_v1 &info);

inline bool frameLocalInfo(__vpiHandle *handle, talos_rt_design_info_v1 &info) {
  return (handle->form == VPIObjectForm::Design ||
          handle->form == VPIObjectForm::Indexed) &&
         infoFor(handle, info) &&
         (info.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL) != 0;
}

PLI_INT32 vpiTypeForHandle(__vpiHandle *handle);
bool semanticCursorFor(__vpiHandle *handle, talos_rt_design_cursor_v1 &cursor);
bool semanticTypeInfo(__vpiHandle *handle, talos_rt_design_cursor_v1 cursor,
                      talos_rt_design_semantic_type_info_v1 &info);
bool semanticEdge(__vpiHandle *handle, talos_rt_design_cursor_v1 cursor,
                  uint32_t ordinal,
                  talos_rt_design_semantic_type_edge_v1 &edge);

inline const talos::reflection::VPIValuePolicyDescriptor *
valuePolicyFor(__vpiHandle *handle) {
  PLI_INT32 type = vpiTypeForHandle(handle);
  const auto *policy =
      type == vpiUndefined
          ? nullptr
          : talos::reflection::findVPIValuePolicy(static_cast<uint32_t>(type));
  if (!policy)
    setError(handle->owner, "vpi_get_value is not defined for this VPI object",
             vpiNotice);
  return policy;
}

inline bool isAssertionLocal(const talos_rt_design_info_v1 &info) {
  return info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
         (info.capabilities & TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL) != 0;
}

bool rejectUnavailableVariableValue(__vpiHandle *handle);
/// Whether `cursor` is an argument or the return variable of a static
/// subroutine that keeps its value where VPI cannot see it (IEEE 1800-2023
/// 13.4.2).
bool isUnstoredVariable(VPIState *state, talos_rt_design_cursor_v1 cursor);
/// Report a failed read of `cursor`, by `message` unless the variable is
/// unstored.
void setReadError(VPIState *state, talos_rt_design_cursor_v1 cursor,
                  const char *message);

bool isUnresolvedTypeAlias(__vpiHandle *handle);

uint32_t sourceInheritanceCapabilities(__vpiHandle *handle);

bool rejectUnavailableInheritanceRelation(__vpiHandle *handle,
                                          uint32_t selector, bool iterate);

bool rejectUnresolvedParameterQuery(__vpiHandle *handle);

struct VPIValueSource {
  VPIObjectForm form = VPIObjectForm::Design;
  talos_rt_design_cursor_v1 cursor{};
  talos_rt_design_cursor_v1 semanticCursor{};
  talos_rt_design_info_v1 info{};
  uint64_t selectionBitOffset = 0;
  uint32_t exactType = 0;
  bool hasSemanticCursor = false;
  bool zeroReplication = false;
  bool primitiveValue = false;
  uint16_t primitiveStrength = 0;
  const talos::reflection::VPIValuePolicyDescriptor *policy = nullptr;
};

bool preparePrimitiveValue(__vpiHandle *handle, VPIValueSource &source);

bool valueSourceFor(
    __vpiHandle *handle,
    const talos::reflection::VPIValuePolicyDescriptor &queryPolicy,
    VPIValueSource &source);

// IEEE 1800-2023 37.17 detail 11 and 37.26 detail 1: whole unpacked arrays,
// structures and unions have no value property. Inspect the physical root
// shape independently of the exact VPI kind.
inline bool isWholeUnpackedAggregate(const talos_rt_design_type_info_v1 &type) {
  return (type.flags & TALOS_RT_DESIGN_TYPE_PACKED) == 0 &&
         (type.kind == TALOS_RT_DESIGN_TYPE_ARRAY ||
          type.kind == TALOS_RT_DESIGN_TYPE_STRUCT ||
          type.kind == TALOS_RT_DESIGN_TYPE_UNION);
}

bool valueRequirementsSatisfied(
    __vpiHandle *handle, const VPIValueSource &source,
    const talos::reflection::VPIValuePolicyDescriptor &policy);

bool resolveObjectTypeValueFormat(__vpiHandle *handle,
                                  const VPIValueSource &source,
                                  PLI_INT32 &format);

PLI_INT32 vpiTypeForHandle(VPIHandleKind kind);

const talos::reflection::VPIPropertyDescriptor *propertyFor(__vpiHandle *handle,
                                                            PLI_INT32 property);

talos_rt_status
optionalPropertyFor(__vpiHandle *handle,
                    const talos::reflection::VPIPropertyDescriptor *descriptor,
                    VPIFixedPropertyValue &value);

bool fixedPropertyFor(
    __vpiHandle *handle,
    const talos::reflection::VPIPropertyDescriptor &descriptor,
    VPIFixedPropertyValue &value);

bool indexedImagePropertyFor(
    __vpiHandle *handle,
    const talos::reflection::VPIPropertyDescriptor &descriptor,
    uint32_t &value);

inline bool allowProtectedSource(__vpiHandle *handle, const char *operation) {
  if (!handle || !handle->protectedObject)
    return true;
  (void)operation;
  setError(handle->owner, "operation is denied for a protected VPI object",
           vpiError);
  return false;
}

bool nameFor(__vpiHandle *handle, std::string &name, bool localMember = false);

struct VPIObjectTimeScale {
  int32_t timeUnit;
  int32_t timePrecision;
};

std::optional<VPIObjectTimeScale> timeScopeFor(__vpiHandle *handle);

inline bool globalTimeExponent(VPIState *state, int32_t &exponent) {
  if (!state || !state->context || !state->context->execution) {
    setError(state, "simulation time metadata is unavailable", vpiNotice);
    return false;
  }
  exponent = state->context->execution->dpi_time_precision;
  return true;
}

bool fullNameForStatement(__vpiHandle *handle, std::string &name);

talos_rt_status
findMatchingDesignObject(VPIState *state, talos_rt_design_cursor_v1 cursor,
                         talos::reflection::VPIObjectSetID targets,
                         talos_rt_design_cursor_v1 *outCursor);

struct StatementNameMatch {
  talos_rt_design_cursor_v1 cursor;
  uint32_t type;
  bool protectedParent;
};

std::optional<StatementNameMatch>
lookupStatementPath(VPIState *state, talos_rt_design_cursor_v1 owner,
                    bool statementOwner, std::string_view path);

inline bool designLookupByName(VPIState *state, std::string_view name,
                               talos_rt_design_cursor_v1 &cursor) {
  return talos_rt_cached_design_lookup(
             state->context, reinterpret_cast<const uint8_t *>(name.data()),
             name.size(), &cursor) == TALOS_RT_OK;
}

bool statementScopeAllowsLookup(__vpiHandle *scope);

inline bool isTypespecVPIKind(uint32_t type) {
  const auto *descriptor = talos::reflection::findVPIObjectKind(type);
  return descriptor && (descriptor->families &
                        talos::reflection::vpiFamilyMask(
                            talos::reflection::VPIObjectFamily::Typespec)) != 0;
}

bool isVariableVPIKind(uint32_t type);

inline bool isSemanticObjectForm(VPIObjectForm form) {
  return form == VPIObjectForm::Typespec ||
         form == VPIObjectForm::TypespecMember ||
         form == VPIObjectForm::Range ||
         form == VPIObjectForm::IntegralConstant;
}

inline bool semanticCursorFor(__vpiHandle *handle,
                              talos_rt_design_cursor_v1 &cursor) {
  if (handle->form != VPIObjectForm::Design) {
    cursor = handle->semanticCursor;
    return cursor.offset != 0;
  }
  return talos_rt_cached_design_semantic_root(
             handle->owner->context, handle->cursor, &cursor) == TALOS_RT_OK;
}

bool semanticElement(__vpiHandle *handle, talos_rt_design_cursor_v1 cursor,
                     talos_rt_design_cursor_v1 &element);

inline bool sourceIndexOrdinal(int64_t left, int64_t right, int64_t index,
                               uint64_t &ordinal, uint64_t &extent) {
  if (left >= right) {
    if (index > left || index < right)
      return false;
    ordinal = static_cast<uint64_t>(left) - static_cast<uint64_t>(index);
    extent = static_cast<uint64_t>(left) - static_cast<uint64_t>(right) + 1;
  } else {
    if (index < left || index > right)
      return false;
    ordinal = static_cast<uint64_t>(index) - static_cast<uint64_t>(left);
    extent = static_cast<uint64_t>(right) - static_cast<uint64_t>(left) + 1;
  }
  return extent != 0 && ordinal < extent;
}

bool unpackedArrayElementCount(__vpiHandle *handle,
                               talos_rt_design_cursor_v1 cursor,
                               uint64_t &count);

bool physicalTypeInfo(__vpiHandle *handle, talos_rt_design_type_info_v1 &type);

bool physicalUnpackedArrayDimensions(__vpiHandle *handle, uint32_t &dimensions);

bool isIndexedArrayMember(const __vpiHandle *handle);

bool isIndexedPackedArrayMember(const __vpiHandle *handle, uint32_t objectType);

bool supportsIndexQuery(const __vpiHandle *handle, uint32_t objectType);

bool staticArrayMemberIndexSteps(__vpiHandle *handle,
                                 std::vector<VPISelectionStep> &steps);

// Ordinary event arrays select immutable event declarations. Class properties
// instead store event references in the receiver (or static backing storage),
// so their selected handles retain the same typed member and a storage slice.
inline bool isStoredClassEventArray(__vpiHandle *source) {
  uint32_t rootType = source->form == VPIObjectForm::Indexed
                          ? source->selectionRootType
                          : static_cast<uint32_t>(vpiTypeForHandle(source));
  if (rootType != vpiNamedEventArray)
    return false;
  VPIClassMemberBinding member{};
  return talos_rt_cached_vpi_class_member(
             source->owner->context, source->cursor, &member) == TALOS_RT_OK &&
         !member.isMethod;
}

inline bool indexedInfoForSteps(__vpiHandle *source,
                                const std::vector<VPISelectionStep> &steps,
                                talos_rt_design_info_v1 &info) {
  if (steps.empty() ||
      talos_rt_cached_design_info(source->owner->context, source->cursor,
                                  &info) != TALOS_RT_OK)
    return false;
  const VPISelectionStep &last = steps.back();
  talos_rt_design_type_info_v1 type{};
  if (last.physicalType.offset == 0 ||
      talos_rt_cached_design_type_info(source->owner->context,
                                       last.physicalType, &type) != TALOS_RT_OK)
    return false;
  info.type_offset = last.physicalType.offset;
  info.bit_width = last.bitWidth;
  if (last.suppressSemanticDimension) {
    info.range_left = 0;
    info.range_right = 0;
  } else {
    info.range_left = type.range_left;
    info.range_right = type.range_right;
  }
  return true;
}

vpiHandle makeIndexedHandle(__vpiHandle *source, uint32_t rootType,
                            talos::reflection::VPIIndexedAccessKind accessKind,
                            std::vector<VPISelectionStep> steps);

vpiHandle
makeInterfaceSelectionHandle(__vpiHandle *source, uint32_t rootType,
                             const std::vector<VPISelectionStep> &steps);

VPIInterModPathEndpoint interModPathEndpointFor(const __vpiHandle &port);

bool sameInterModPathEndpoint(const VPIInterModPathEndpoint &first,
                              const VPIInterModPathEndpoint &second);

vpiHandle
makeInterModPathEndpointHandle(VPIState *state,
                               const VPIInterModPathEndpoint &endpoint);

vpiHandle makeIndexedPrefix(__vpiHandle *source, size_t count);

// Dynamic arrays, queues and associative arrays: their storage holds a
// managed container reference, not element values.
inline bool isManagedArrayKind(uint32_t kind) {
  return kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
         kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE ||
         kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY;
}

void noticeManagedElementsUnavailable(VPIState *state);

bool hasManagedArrayDimensionBelow(__vpiHandle *handle,
                                   talos_rt_design_cursor_v1 semantic);

bool isVirtualInterfaceSequence(__vpiHandle *source,
                                talos_rt_design_cursor_v1 semantic);

bool readManagedSelectionWord(__vpiHandle *source,
                              const std::vector<VPISelectionStep> &steps,
                              uint64_t &word);

bool sequentialContainerElement(__vpiHandle *source,
                                talos_rt_design_cursor_v1 semantic,
                                uint64_t word, std::optional<uint64_t> index,
                                VPIContainerElementSnapshot &snapshot);

bool readInterfaceAssociativeElement(
    __vpiHandle *source, talos_rt_design_cursor_v1 semantic, uint64_t word,
    const VPIAssociativeSelection &key, std::vector<uint8_t> &value,
    const talos_rt_element_type_v1 **element = nullptr);

bool appendIndexedSelection(__vpiHandle *source,
                            talos::reflection::VPIIndexedAccessKind accessKind,
                            int64_t index,
                            std::vector<VPISelectionStep> &steps);

bool appendAggregateMemberSelection(
    __vpiHandle *source, talos::reflection::VPIIndexedAccessKind accessKind,
    uint32_t edgeIndex, std::vector<VPISelectionStep> &steps);

vpiHandle handleByAggregateMember(__vpiHandle *source, uint32_t edgeIndex);

vpiHandle handleRelationByIndices(
    __vpiHandle *source,
    const talos::reflection::VPIIndexedAccessDescriptor &access,
    PLI_INT32 count, const PLI_INT32 *indices);

vpiHandle makeSnapshotHandle(VPIState *state, talos_rt_design_cursor_v1 source,
                             std::shared_ptr<const VPISnapshotValue> value);

std::shared_ptr<const VPISnapshotValue>
snapshotBitSelection(__vpiHandle *source,
                     std::shared_ptr<const VPISnapshotValue> parent,
                     int64_t index);

vpiHandle handleByIndices(vpiHandle opaque, PLI_INT32 count,
                          const PLI_INT32 *indices,
                          bool directNameLookup = false);

vpiHandle handleSyntheticSelectionByName(VPIState *state,
                                         const std::string &name,
                                         bool classDefinitionOrigin);

size_t indexedParentPrefixCount(const __vpiHandle *handle);

inline bool isEmptyDimension(uint32_t kind) {
  return kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
         kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE ||
         kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY ||
         kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_OPEN_ARRAY;
}

bool functionReturnVariable(__vpiHandle *function, __vpiHandle &variable);

PLI_INT32 functionReturnProperty(__vpiHandle *function, PLI_INT32 property);

bool isDimensionForTypespec(uint32_t publicType, uint32_t semanticKind,
                            uint32_t semanticFlags,
                            bool suppressDimension = false);

bool isDimensionForVPIObject(uint32_t publicType, uint32_t semanticKind,
                             uint32_t semanticFlags,
                             bool suppressDimension = false);

void copyUseRecipe(__vpiHandle &iterator, const __vpiHandle &source);

vpiHandle makeThreadIterator(__vpiHandle *source, PLI_INT32 selector,
                             std::vector<uint64_t> processes);

vpiHandle makeFrameLocalHandle(VPIState *state, uint64_t activation,
                               const VPIFrameLocalBinding &local);

inline vpiHandle frameLocalByName(__vpiHandle *source, std::string_view name) {
  auto frame = source->owner->frames.find(source->frameActivation);
  if (frame == source->owner->frames.end())
    return nullptr;
  std::vector<VPIFrameLocalBinding> locals;
  auto status = talos_rt_cached_vpi_frame_locals(
      source->owner->context, frame->second.lexicalCodeUnit,
      frame->second.lexicalScope, locals);
  if (status != TALOS_RT_OK) {
    setError(source->owner, "frame automatic declaration lookup failed",
             status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
    return nullptr;
  }
  for (const auto &local : locals) {
    VPIFixedPropertyValue declared{};
    if (talos_rt_cached_vpi_fixed_property(source->owner->context,
                                           local.declaration, vpiName,
                                           &declared) != TALOS_RT_OK)
      continue;
    if (std::string_view(reinterpret_cast<const char *>(declared.stringData),
                         declared.stringSize) == name)
      return makeFrameLocalHandle(source->owner, source->frameActivation,
                                  local);
  }
  return nullptr;
}

bool interfaceArrayExtent(__vpiHandle *source,
                          const std::vector<VPISelectionStep> &steps,
                          talos_rt_design_cursor_v1 semantic, int64_t &left,
                          int64_t &right, uint64_t &count);

bool managedContainerLength(__vpiHandle *handle, uint64_t &count);

bool liveArrayRangeBounds(__vpiHandle *range, int64_t &left, int64_t &right,
                          uint64_t &count);

bool collectInterfaceArraySelections(
    __vpiHandle *source,
    std::vector<std::vector<VPISelectionStep>> &selections);

struct VPIFixedArrayShape {
  std::vector<std::pair<int64_t, int64_t>> dimensions;
  uint64_t count = 1;
  uint32_t elementTypespec = 0;
};

bool fixedArrayShape(__vpiHandle *source, VPIFixedArrayShape &shape);

bool netArrayShape(__vpiHandle *source, VPIFixedArrayShape &shape);

inline bool checkedWordCount(uint64_t width, uint64_t bitsPerWord,
                             size_t &count) {
  if (width == 0 || bitsPerWord == 0)
    return false;
  uint64_t words = (width - 1) / bitsPerWord + 1;
  if (words > std::numeric_limits<size_t>::max())
    return false;
  count = static_cast<size_t>(words);
  return true;
}

inline bool isShortRealVPIType(PLI_INT32 type) {
  return type == vpiShortRealVar || type == vpiShortRealNet;
}

bool decodeRealBits(__vpiHandle *handle, PLI_INT32 type, uint64_t width,
                    uint64_t bits, double &result);

bool encodeRealBits(__vpiHandle *handle, PLI_INT32 type, uint64_t width,
                    double source, uint64_t &result);

talos_rt_status readFrameReference(VPIState *state,
                                   const VPIFrameReference &reference,
                                   talos_rt_design_cursor_v1 declaration,
                                   const talos_rt_design_info_v1 &info,
                                   uint64_t firstBit, uint64_t bitWidth,
                                   uint64_t *value, uint64_t *unknown);

talos_rt_status readClassMemberBits(__vpiHandle *handle,
                                    talos_rt_design_cursor_v1 cursor,
                                    uint64_t firstBit, uint64_t bitWidth,
                                    uint64_t *value, uint64_t *unknown);

talos_rt_status readTaggedSelection(__vpiHandle *source,
                                    const std::vector<VPISelectionStep> &steps,
                                    uint64_t firstBit, uint64_t bitWidth,
                                    uint64_t *value, uint64_t *unknown);

bool readValue(__vpiHandle *, const VPIValueSource &, std::vector<uint64_t> &,
               std::vector<uint64_t> &);

std::shared_ptr<VPISnapshotValue>
snapshotMailboxValue(__vpiHandle *, talos_rt_gc_lane_v1 *,
                     talos_rt_design_cursor_v1,
                     const talos_rt_element_type_v1 &, const uint8_t *, bool);

struct VPIExpressionPhase {
  uint32_t operand;
  talos_rt_design_cursor_v1 semantic{};
  uint64_t width = 0;
  bool hasAlternatives = false;
};

bool readExpressionValue(__vpiHandle *handle, const VPIExpressionInfo &rootInfo,
                         std::vector<uint64_t> &value,
                         std::vector<uint64_t> &unknown,
                         VPIExpressionPhase *phase = nullptr);

bool readValue(__vpiHandle *handle, const VPIValueSource &source,
               std::vector<uint64_t> &value, std::vector<uint64_t> &unknown);

bool readManagedStateWord(__vpiHandle *handle,
                          const talos_rt_design_info_v1 &info,
                          VPIObjectForm form, talos_rt_design_cursor_v1 cursor,
                          uint64_t selectionBitOffset, uint64_t &word);

bool readManagedStateWord(__vpiHandle *handle, uint64_t &word);

bool managedArrayElementCount(__vpiHandle *handle,
                              talos_rt_design_cursor_v1 semantic,
                              uint64_t &count);

bool readManagedStateWord(__vpiHandle *handle, const VPIValueSource &source,
                          uint64_t &word);

class ScopedManagedWordRoot {
public:
  ScopedManagedWordRoot(talos_rt_gc_lane_v1 *lane,
                        talos_rt_managed_word_v1 *word)
      : lane(lane),
        status(talos_rt_v1_gc_managed_root_push(lane, &root, word)) {}
  ScopedManagedWordRoot(const ScopedManagedWordRoot &) = delete;
  ScopedManagedWordRoot &operator=(const ScopedManagedWordRoot &) = delete;
  ~ScopedManagedWordRoot() {
    if (status == TALOS_RT_OK)
      (void)talos_rt_v1_gc_managed_root_pop(lane, &root);
  }
  talos_rt_status getStatus() const { return status; }

private:
  talos_rt_gc_lane_v1 *lane = nullptr;
  talos_rt_gc_managed_root_v1 root{};
  talos_rt_status status = TALOS_RT_INVALID_HANDLE;
};

bool managedStringLength(__vpiHandle *handle,
                         const talos_rt_design_info_v1 &info,
                         VPIObjectForm form, talos_rt_design_cursor_v1 cursor,
                         uint64_t selectionBitOffset, PLI_INT32 &length);

inline bool logicBit(const std::vector<uint64_t> &plane, uint64_t bit) {
  return (plane[static_cast<size_t>(bit / 64)] & (uint64_t{1} << (bit % 64))) !=
         0;
}

inline void setLogicBit(std::vector<uint64_t> &plane, uint64_t bit) {
  plane[static_cast<size_t>(bit / 64)] |= uint64_t{1} << (bit % 64);
}

bool valueSigned(__vpiHandle *handle, const talos_rt_design_info_v1 &objectInfo,
                 PLI_INT32 type, bool hasSemanticCursor,
                 talos_rt_design_cursor_v1 semanticCursor);

bool valueSigned(__vpiHandle *handle,
                 const talos_rt_design_info_v1 &objectInfo);

bool valueSigned(__vpiHandle *handle, const VPIValueSource &source);

bool formatRadixValue(std::string &result, const std::vector<uint64_t> &value,
                      const std::vector<uint64_t> &unknown, uint64_t width,
                      unsigned digitBits);

inline void maskValueWidth(std::vector<uint64_t> &value, uint64_t width) {
  const unsigned tail = static_cast<unsigned>(width % 64);
  if (tail != 0)
    value.back() &= (uint64_t{1} << tail) - 1;
}

void formatDecimalValue(std::string &result,
                        const std::vector<uint64_t> &source,
                        const std::vector<uint64_t> &unknown, uint64_t width,
                        bool isSigned);

long double logicToReal(const std::vector<uint64_t> &value,
                        const std::vector<uint64_t> &unknown, uint64_t width,
                        bool isSigned);

void packStringBits(std::string_view bytes, uint64_t width,
                    std::vector<uint64_t> &value);

struct VPISelectedSpan {
  talos_rt_design_cursor_v1 cursor{};
  talos_rt_design_info_v1 info{};
  uint32_t exactType = 0;
  uint64_t offset = 0;
  uint64_t width = 0;
};

bool readKnownExpressionInteger(__vpiHandle *expression, int64_t &result);

/// Whether `handle` is an expression that selects an element of an array
/// variable or a member of a structure or union.
bool isElementSelection(__vpiHandle *handle, VPIExpressionInfo *out);

/// The element or member that such an expression selects now, as an object of
/// its variable, or null when an index is unknown or out of range.
vpiHandle selectedElement(__vpiHandle *handle,
                          const VPIExpressionInfo &expression);

talos_rt_status selectedObjectSpan(__vpiHandle *handle,
                                   const VPIValueSource &initial,
                                   uint64_t width, bool forwardScalarConcat,
                                   VPISelectedSpan &span);

bool isSourceSelection(__vpiHandle *handle, VPIExpressionInfo *out = nullptr);

talos_rt_status selectedUseRanges(__vpiHandle *handle,
                                  std::vector<VPIRelationRange> &ranges);

talos_rt_status
selectedNetConnections(__vpiHandle *handle, uint32_t selector,
                       std::vector<VPIConnectionTarget> &targets);

bool decodeValue(__vpiHandle *handle, const s_vpi_value *source, uint64_t width,
                 PLI_INT32 exactType, std::vector<uint64_t> &value,
                 std::vector<uint64_t> &unknown);

vpiHandle namedEventWaitingProcesses(__vpiHandle *source);

void reportWriteFailure(VPIState *state, const talos_rt_design_info_v1 &root,
                        talos_rt_status status);

bool selectsTaggedUnionMember(__vpiHandle *handle);

void depositBits(std::vector<uint64_t> &to, uint64_t offset,
                 const uint64_t *from, uint64_t width);

struct VPINetWord {
  uint64_t offset, width;
};

bool writeSelection(
    VPIState *state, talos_rt_design_cursor_v1 storage, uint64_t offset,
    const uint64_t *value, const uint64_t *unknown, uint64_t width,
    DesignWritePropagation propagation = DesignWritePropagation::Notify,
    std::optional<VPINetWord> word = std::nullopt);

// A pending put lands where the Pre-NBA callbacks (cbNBASynch) run
// (applyScheduledPuts), a point generated code passes by when it runs a
// slot's NBA region itself. A put due in a later slot, or made from inside
// the running slot (cbValueChange, cbNBASynch, a DPI import), needs the
// observation demand a cbNBASynch callback holds (observesRunningState), so
// that the runtime reaches that point and the put lands in the same
// execution state as a cbNBASynch callback's vpiNoDelay put would.
//
// A zero-delay put made from a callback that runs at a region boundary of
// the slot does not need it: a time callback (cbAfterDelay, cbNextSimTime,
// cbAtStartOfSimTime) in Pre-Active, before the slot's Active events, a
// cbReadWriteSynch callback in Post-NBA here, or a cbAtEndOfSimTime callback
// in Pre-Postponed (IEEE 1800-2023 Table 4-1, 4.4.3.2, 4.4.3.4, 4.4.3.9).
// The put makes the slot's Pre-NBA point due at once (4.4.3.3: Pre-NBA
// callbacks run "before the events in the NBA region are evaluated"), and
// every way the slot can reach its NBA updates from such a callback passes
// that point first:
// - The runtime scheduler runs the callback from its own region selection
//   (runScheduler), with no generated continuation on the stack. It neither
//   ends the slot nor advances time while the point is due (4.5: "while (any
//   region in [Active ... Pre-Postponed] is nonempty)"), and selects it ahead
//   of every NBA update.
// - The generated clock loop of a runtime-calendar plan runs a time callback
//   when it enters the slot of a clock edge (runPreActiveVPIUnlocked) and
//   keeps the edge. Each NBA commit of its coordinator follows a runtime cut
//   (prepareEvalNBALocal; prepareQuietEvalNBA reuses no cut under
//   write-capable VPI, see vpiQuietBeforeNBA), and the slot ends in a runtime
//   drain (talos_rt_v1_scheduler_drain_periodic_aot).
// - A coordinator stops before committing its NBA updates while the point is
//   due: one the runtime runs asks at its cut
//   (talos_rt_v1_scheduler_runtime_work_pending), and a runtime-calendar cut
//   hands the continuation back (evalCutHandoffUnlocked). The runtime then
//   lands the put and resumes it (resumeAbortedCoordinatorUnlocked).
// So the put lands first, through the external write a vpiNoDelay put takes
// (applyScheduledPuts), and the restore a lease would force (every
// fanned-out wait, talos_rt_aot_observation_demand_changed_unlocked) would
// serve nothing. A worker thread acting for the simulation inside such a
// callback (docs/vpi.md) makes its put from the same point, which
// activeTimeReason records.
inline CallbackBoundary callbackBoundary(const VPIState *state) {
  switch (state->activeTimeReason) {
  case cbAfterDelay:
  case cbNextSimTime:
  case cbAtStartOfSimTime:
    return CallbackBoundary::PreActive;
  case cbReadWriteSynch:
  case cbAtEndOfSimTime:
    return CallbackBoundary::Settled;
  default:
    return CallbackBoundary::None;
  }
}

vpiHandle virtualInterfaceActual(__vpiHandle *source);

bool readClockingPrefix(__vpiHandle *source, uint32_t expectedKind,
                        talos_rt_design_cursor_v1 &target);

bool readVirtualClockingActual(__vpiHandle *source,
                               talos_rt_design_cursor_v1 &actual);

struct VPIClassReference {
  talos_rt_object_v1 *object = nullptr;
  uint64_t identity = 0;
  uint64_t logicalProcess = 0;
  talos_rt_design_cursor_v1 semantic{};
};

bool readClassReference(__vpiHandle *source, talos_rt_gc_lane_v1 *lane,
                        VPIClassReference &reference);

vpiHandle makeClassObjectHandle(__vpiHandle *source);

vpiHandle classObjectTypespec(__vpiHandle *handle);

std::shared_ptr<VPISnapshotValue>
snapshotMailboxValue(__vpiHandle *source, talos_rt_gc_lane_v1 *lane,
                     talos_rt_design_cursor_v1 semantic,
                     const talos_rt_element_type_v1 &element,
                     const uint8_t *bytes, bool variableView = false);

const VPISnapshotValue *snapshotParentValue(__vpiHandle *source,
                                            const VPISnapshotValue &value);

bool snapshotArraySize(__vpiHandle *source, uint64_t &size);

vpiHandle snapshotChildren(__vpiHandle *source, PLI_INT32 selector);

vpiHandle classMessages(__vpiHandle *source);

vpiHandle makeReceiverHandle(__vpiHandle *source);

vpiHandle classPathByName(__vpiHandle *source, std::string_view path);

} // namespace talos::runtime::vpi

vpi::VPIUserTaskSite *userTaskForHandle(__vpiHandle *handle);

namespace talos::runtime::vpi {

inline void shutdownValueChangeCallbacks(VPIState *state) {
  ContextMutexLock lock(state->context);
  for (auto &[offset, root] : state->valueChangeRoots)
    if (root) {
      talos_rt_unregister_signal_wait_unlocked(state->context,
                                               root->subscriptions);
      if (!root->watchedRoots.empty())
        talos_rt_unobserve_writers_unlocked(state->context, root->resolvedNet,
                                            root->watchedRoots,
                                            root->watchedActors);
    }
  auto &pending = state->context->pendingDesignComputedWaiters;
  pending.erase(std::remove(pending.begin(), pending.end(), 0), pending.end());
}

} // namespace talos::runtime::vpi

#endif // TALOS_RUNTIME_LIB_VPISHARED_H
