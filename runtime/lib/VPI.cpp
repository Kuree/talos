//===- VPI.cpp - Single-context IEEE VPI compatibility shim ---------------===//

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "RuntimeInternal.h"

#include "DesignBytecodeNets.h"
#include "ProcessContext.h"
#include "ProcessShared.h"
#include "VPIDesignForce.h"
#include "VPIExpressionValue.h"
#include "VPIGateDelays.h"
#include "VPIHandleToken.h"
#include "VPIInternal.h"
#include "VPIPackedCallbackValue.h"
#include "VPIStaticChangeTarget.h"
#include "VPITimingCheckAccess.h"
#include "VPIValueChange.h"
#include "VPIValueChangeQueue.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIAssertionExpressionSlots.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Reflection/VPITimingCheck.h"
#include "talos/Runtime/StableHandle.h"
#include "talos/Runtime/TimingPathDelays.h"
#include "talos/Version.h"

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
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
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

namespace {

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

bool sameAssociativeSelection(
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

} // namespace

struct __vpiHandle {
  VPIState *owner = nullptr;
  uintptr_t token = 0;
  VPIHandleKind kind = VPIHandleKind::Object;
  VPIObjectForm form = VPIObjectForm::Design;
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
  std::vector<VPISelectionStep> selectionSteps;
  bool hasInfo = false;
  talos_rt_design_info_v1 info{};
  // Callback iteration snapshots registrations because callbacks may remove
  // peers during dispatch. Immutable design iterators use cursors or relation
  // indices directly and never populate this vector.
  std::vector<talos_rt_design_cursor_v1> items;
  std::vector<VPIInterModPathEndpoint> interModPathEndpoints;
  std::vector<VPIConnectionTarget> connectionItems;
  bool connectionIterator = false;
  uint64_t assignmentOffset = 0;
  std::vector<uint64_t> timeQueueItems;
  std::vector<uint64_t> threadItems;
  std::vector<VPIFrameLocalBinding> localItems;
  bool localIterator = false;
  std::shared_ptr<const VPISnapshotValue> snapshot;
  std::vector<std::shared_ptr<const VPISnapshotValue>> snapshotItems;
  std::vector<VPISelectionStep> indexItems;
  // Paths keep declaration identity and indices; they never retain a container.
  std::vector<std::vector<VPISelectionStep>> liveArraySelections;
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
  VPISemanticIteratorKind semanticIterator = VPISemanticIteratorKind::None;
  bool hasUse = false;
  bool useStatement = false;
  bool useSuppressSemanticAlias = false;
  bool useSuppressSemanticDimension = false;
  bool useClassDefinitionOrigin = false;
  bool useProtectedObject = false;
  uint32_t useType = 0;
  talos_rt_design_cursor_v1 useCursor{};
  VPIObjectForm useForm = VPIObjectForm::Design;
  talos_rt_design_cursor_v1 useSemanticCursor{};
  uint32_t useSemanticEdge = 0;
  int64_t useIntegralValue = 0;
  uint32_t useSelectionRootType = 0;
  talos::reflection::VPIIndexedAccessKind useSelectionAccessKind =
      talos::reflection::VPIIndexedAccessKind::VariableElement;
  uint64_t useSelectionBitOffset = 0;
  PLI_INT32 useAllocationScheme = vpiOtherScheme;
  std::vector<VPISelectionStep> useSelectionSteps;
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
  std::shared_ptr<VPIValueChangeBinding> changeBinding;
};

static bool decompileSnapshot(__vpiHandle *handle,
                              const VPISnapshotValue &value,
                              std::string &result);

namespace {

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
};

vpiHandle registerValueChangeCallback(VPIState *state, p_cb_data data);
PLI_INT32 removeValueChangeCallback(VPIState *state, __vpiHandle *handle);
vpiHandle valueChangeObject(VPIState *state, VPIValueChangeBinding &binding);
bool deliverValueChanges(VPIState *state, bool applicationReturned);
/// Whether the running callback runs at a region boundary of the time slot,
/// with no generated continuation on the stack: a time callback
/// (cbAfterDelay, cbNextSimTime, cbAtStartOfSimTime) in Pre-Active, before
/// the slot's Active events, a cbReadWriteSynch callback in Post-NBA, or a
/// cbAtEndOfSimTime callback in Pre-Postponed (IEEE 1800-2023 Table 4-1,
/// 4.4.3.2, 4.4.3.4, 4.4.3.9).
bool callbackAtRegionBoundary(const VPIState *state);
/// Whether a first native watch can begin from the running call: its writers
/// publish from their next activation (talos_rt_observe_writers_unlocked), so
/// every generated activation that is running then must be one the runtime
/// holds, which publishes each change itself. That is the caller's
/// activation when the call comes from a callback the runtime dispatches or
/// from an activation it executes (runtimeHoldsActivation), whatever the
/// caller (a calltf, a context import, a callback nested in either), and no
/// application routine that generated code called from an activation the
/// runtime does not hold waits beneath (UnheldApplicationCall). Updates staged
/// before the watch still commit unpublished: see VPIState::watchHandoffRoots.
bool watchCanBeginUnlocked(const talos_rt_context *context) {
  return context->vpiUnheldCallers == 0 &&
         (context->vpiTimeCallbackActive || runtimeHoldsActivation(context));
}
void shutdownValueChangeCallbacks(VPIState *state);

// Share the existing cold reset/signal gates. Ordinary timer callbacks with
// neither pending client effects nor signal watches retain one empty check.
void refreshCallbackIngress(VPIState *state) {
  const bool changes = state->valueChanges.pendingCount() != 0;
  state->pendingClientReturn = changes || state->pendingReset.has_value();
  state->eventCallbackDemand = changes;
#if TALOS_RT_VPI_SIGNALS
  state->eventCallbackDemand |= state->watchedSignals != 0;
#endif
}

// VPI is callable from the simulation thread (startup, callbacks, and
// reentrant DPI on that thread), and from a thread acting for a simulation
// that waits inside a callback (ActingThread). A process-global binding would
// authorize debugger transport/signal threads at any time and race callback
// scratch state.
// The indirection lets context destruction on another thread atomically revoke
// the simulation thread's binding before freeing the context-owned state.
// activeSlotOwner keeps the thread's slot alive; readers use the plain pointer,
// which, unlike a thread_local with a destructor, needs no initialization check.
thread_local std::shared_ptr<VPIActiveSlot> activeSlotOwner;
thread_local VPIActiveSlot *activeSlot = nullptr;
// Compatibility extension (docs/vpi.md): cocotb's bridge runs Python on
// another thread while the simulation thread waits inside a VPI callback, and
// that thread calls VPI. A thread with no simulation of its own acts, for the
// length of one VPI call (ActingThread), for the one simulation inside an
// application callback (claimWaitingState).
thread_local VPIState *actingState = nullptr;
std::atomic<uintptr_t> nextHandleToken{1};

VPIState *boundState() {
  return activeSlot ? activeSlot->state.load(std::memory_order_acquire)
                    : nullptr;
}

VPIState *currentState() {
  VPIState *state = boundState();
  return state ? state : actingState;
}

std::mutex liveStatesMutex;
VPILiveState *firstLiveState = nullptr;

VPILiveState::VPILiveState(VPIState *state) : state(state) {
  std::lock_guard<std::mutex> lock(liveStatesMutex);
  next = firstLiveState;
  if (next)
    next->previous = this;
  firstLiveState = this;
}

VPILiveState::~VPILiveState() {
  std::lock_guard<std::mutex> lock(liveStatesMutex);
  (previous ? previous->next : firstLiveState) = next;
  if (next)
    next->previous = previous;
}

/// Claims, for a thread with no simulation of its own, the simulation it may
/// act for: the only one in the process inside an application callback, if
/// no other thread acts for it. The simulation thread waits in the callback
/// until the call returns (the extension's contract), so the state outlives
/// the claim, which ActingThread releases.
VPIState *claimWaitingState() {
  std::lock_guard<std::mutex> lock(liveStatesMutex);
  VPIState *found = nullptr;
  for (VPILiveState *live = firstLiveState; live; live = live->next) {
    if (!live->state->applicationCallbacks.load(std::memory_order_acquire))
      continue;
    if (found)
      return nullptr;
    found = live->state;
  }
  if (!found || found->acting.exchange(true, std::memory_order_acquire))
    return nullptr;
  return found;
}

/// An application callback running; until it returns, another thread may act
/// for the simulation (claimWaitingState).
class ApplicationCallback {
public:
  explicit ApplicationCallback(VPIState *state) : state(state) {
    state->applicationCallbacks.store(
        state->applicationCallbacks.load(std::memory_order_relaxed) + 1,
        std::memory_order_release);
  }
  ~ApplicationCallback() {
    state->applicationCallbacks.store(
        state->applicationCallbacks.load(std::memory_order_relaxed) - 1,
        std::memory_order_release);
  }
  ApplicationCallback(const ApplicationCallback &) = delete;
  ApplicationCallback &operator=(const ApplicationCallback &) = delete;

private:
  VPIState *state;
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

void clearActiveState(VPIState *state) {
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
              const char *code = "TALOS_VPI") {
  if (!state)
    return;
  // The level comes first, so that an error whose text cannot be stored,
  // such as an allocation failure, is still reported.
  state->errorLevel = level;
  TALOS_RT_TRY {
    state->errorMessage = message ? message : "VPI error";
    state->errorCode = code;
  }
  TALOS_RT_CATCH_ALL {
    state->errorMessage.clear();
    state->errorCode.clear();
  }
}

bool isSystemTfName(std::string_view name) noexcept {
  return name.size() > 1 && name.front() == '$' &&
         std::all_of(name.begin() + 1, name.end(), [](unsigned char c) {
           return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '$';
         });
}

bool isSystemFuncType(int32_t type) noexcept {
  return type >= vpiIntFunc && type <= vpiSizedSignedFunc;
}

bool dynamicHandleIsLive(const __vpiHandle &handle, talos_rt_gc_lane_v1 *lane) {
  ManagedObjectLease lease;
  return talos_rt_managed_object_acquire(lane, handle.dynamicObject,
                                         TALOS_RT_MANAGED_INVALID,
                                         &lease) == TALOS_RT_OK &&
         talos_rt_v1_object_id(handle.dynamicObject) == handle.dynamicIdentity;
}

// Only the VPI owner thread mutates its handle registry. Collection may run
// on another lane, so use its existing atomic collection counter to defer
// reclamation until the next outer VPI call. Never acquire the transaction
// lock from inside the collector, or erase a handle borrowed by a nested call.
void pruneDynamicHandles(VPIState *state) {
  if (!state->hasDynamicHandles || state->callDepth || state->callbackDepth)
    return;
  talos_rt_gc_statistics_v1 statistics{};
  if (talos_rt_v1_gc_statistics(state->context, &statistics) != TALOS_RT_OK ||
      statistics.collection_count == state->lastClassCollection)
    return;
  ManagedExecutionScope managed(state->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
    return;
  // Entering the lane may have waited for another collection. Snapshot only
  // after entry, so a later collection always causes another pruning pass.
  if (talos_rt_v1_gc_statistics(state->context, &statistics) != TALOS_RT_OK)
    return;
  state->hasDynamicHandles = false;
  for (auto entry = state->handles.begin(); entry != state->handles.end();) {
    const __vpiHandle &handle = *entry->second;
    if (handle.dynamicObject &&
        !dynamicHandleIsLive(handle, managed.getLane())) {
      entry = state->handles.erase(entry);
      continue;
    }
    state->hasDynamicHandles |= handle.dynamicObject != nullptr;
    ++entry;
  }
  state->lastClassCollection = statistics.collection_count;
}

// IEEE 37.3.7-37.3.8: a thread ends with its execution, unlike the process
// class object whose scheduler tombstone remains a valid process reference.
// Exported tasks use a distinct scheduler executor to preserve the host C
// stack. VPI exposes the source thread that entered that DPI call chain.
uint64_t sourceThread(VPIState *state, uint64_t executor) {
  ContextMutexLock lock(state->context);
  auto found = state->threadSources.find(executor);
  return found == state->threadSources.end() ? executor : found->second;
}

bool threadIsLive(VPIState *state, uint64_t logicalProcess) {
  logicalProcess = sourceThread(state, logicalProcess);
  talos_rt_process_state status{};
  return talos_rt_v1_process_status(state->context, logicalProcess, &status) ==
             TALOS_RT_OK &&
         status != TALOS_RT_PROCESS_FINISHED &&
         status != TALOS_RT_PROCESS_KILLED;
}

bool hasThreadLifetime(const __vpiHandle &handle) {
  return handle.form == VPIObjectForm::Thread ||
         (handle.kind == VPIHandleKind::Iterator && handle.hasUse &&
          handle.useForm == VPIObjectForm::Thread);
}

void pruneThreadHandles(VPIState *state) {
  if (!state->hasThreadHandles || state->callDepth || state->callbackDepth)
    return;
  state->hasThreadHandles = false;
  for (auto entry = state->handles.begin(); entry != state->handles.end();) {
    const auto &handle = *entry->second;
    if (hasThreadLifetime(handle)) {
      if (!threadIsLive(state, handle.logicalProcess)) {
        entry = state->handles.erase(entry);
        continue;
      }
      state->hasThreadHandles = true;
    }
    ++entry;
  }
}

uint64_t topFrame(VPIState *state, uint64_t logicalProcess) {
  logicalProcess = sourceThread(state, logicalProcess);
  auto stack = state->frameStacks.find(logicalProcess);
  return stack == state->frameStacks.end() || stack->second.empty()
             ? 0
             : stack->second.back();
}

bool frameIsLive(VPIState *state, uint64_t activation) {
  ContextMutexLock lock(state->context);
  auto found = state->frames.find(activation);
  return found != state->frames.end() &&
         (!found->second.logicalProcess ||
          threadIsLive(state, found->second.logicalProcess));
}

void pruneFrameHandles(VPIState *state) {
  if (!state->hasFrameHandles || state->callDepth || state->callbackDepth ||
      state->frameGeneration == state->lastPrunedFrameGeneration)
    return;
  state->hasFrameHandles = false;
  for (auto entry = state->handles.begin(); entry != state->handles.end();) {
    if (entry->second->frameActivation) {
      if (!frameIsLive(state, entry->second->frameActivation)) {
        entry = state->handles.erase(entry);
        continue;
      }
      state->hasFrameHandles = true;
    }
    ++entry;
  }
  state->lastPrunedFrameGeneration = state->frameGeneration;
}

void deliverErrorCallbacks(VPIState *state, PLI_INT32 reason) noexcept;

class VPICallScope {
public:
  VPICallScope() : state(currentState()) {
    if (!state && (state = claimWaitingState()))
      acting.emplace(state);
    if (state) {
      state->errorLevel = 0;
      pruneDynamicHandles(state);
      pruneThreadHandles(state);
      pruneFrameHandles(state);
      ++state->callDepth;
    }
  }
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

VPIState *requireState() {
  VPIState *state = currentState();
  if (!state)
    return nullptr;
  if (state->phase == VPIPhase::StartupRestricted ||
      state->phase == VPIPhase::BeforeEndCompile) {
    setError(state,
             "only callback and system-task registration is allowed during "
             "VPI startup");
    return nullptr;
  }
  return state;
}

// The simulation data structure is still being built during compiletf
// (IEEE 1800-2023 38.37.1, lines 74603–74609). Reject writes to that structure.
bool rejectCompiletfMutation(VPIState *state, const char *message) {
  if (!state || state->phase != VPIPhase::CompilingSystemTasks)
    return false;
  setError(state, message);
  return true;
}

__vpiHandle *findHandle(vpiHandle opaque) {
  VPIState *state = requireState();
  const uintptr_t token = reinterpret_cast<uintptr_t>(opaque);
  if (!state || !token) {
    setError(state, "invalid or released VPI handle");
    return nullptr;
  }
  __vpiHandle *handle = state->handles.lookup(token);
  if (!handle || handle->owner != state) {
    setError(state, "invalid or released VPI handle");
    return nullptr;
  }
  if (hasThreadLifetime(*handle) &&
      !threadIsLive(state, handle->logicalProcess)) {
    setError(state, "invalid or finished VPI thread handle");
    return nullptr;
  }
  if (handle->frameActivation && !frameIsLive(state, handle->frameActivation)) {
    setError(state, "invalid or completed VPI frame handle");
    return nullptr;
  }
  if (handle->dynamicObject) {
    ManagedExecutionScope managed(state->context);
    if (managed.getStatus() != TALOS_RT_OK || !managed.getLane() ||
        !dynamicHandleIsLive(*handle, managed.getLane())) {
      setError(state, "invalid or reclaimed VPI class object handle");
      return nullptr;
    }
  }
  return handle;
}

__vpiHandle *validate(vpiHandle opaque,
                      VPIHandleKind kind = VPIHandleKind::Object) {
  __vpiHandle *handle = findHandle(opaque);
  if (!handle || handle->kind != kind) {
    setError(requireState(), "wrong-kind VPI handle");
    return nullptr;
  }
  return handle;
}

vpiHandle keepHandle(VPIState *state, std::unique_ptr<__vpiHandle> handle) {
  uintptr_t token = 0;
  if (!talos::runtime::allocateVPIHandleToken(nextHandleToken, token)) {
    setError(state, "VPI handle identifier space is exhausted", vpiSystem);
    return nullptr;
  }
  handle->token = token;
  auto inserted = state->handles.try_emplace(token, std::move(handle));
  if (!inserted.second) {
    setError(state, "VPI handle identifier collision", vpiInternal);
    return nullptr;
  }
  return reinterpret_cast<vpiHandle>(token);
}

vpiHandle makeThreadHandle(VPIState *state, uint64_t logicalProcess) {
  logicalProcess = sourceThread(state, logicalProcess);
  if (!threadIsLive(state, logicalProcess))
    return nullptr;
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->form = VPIObjectForm::Thread;
    handle->exactVpiType = vpiThread;
    handle->logicalProcess = logicalProcess;
    handle->allocationScheme = vpiAutomaticScheme;
    state->hasThreadHandles = true;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI thread handle", vpiSystem);
    return nullptr;
  }
}

vpiHandle makeFrameHandle(VPIState *state, uint64_t activation) {
  if (!activation || !frameIsLive(state, activation))
    return nullptr;
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->form = VPIObjectForm::Frame;
    handle->exactVpiType = vpiFrame;
    handle->frameActivation = activation;
    handle->allocationScheme = vpiAutomaticScheme;
    state->hasFrameHandles = true;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI frame handle", vpiSystem);
    return nullptr;
  }
}

// These are scheduler parent identities, not source scopes or activation
// frames. Keep completed ancestors out of the transient thread object graph.
vpiHandle threadParent(__vpiHandle *source) {
  uint64_t parent = 0;
  auto *context = source->owner->context;
  {
    ContextMutexLock lock(context);
    const uint64_t token = source->logicalProcess;
    if (context->activeLogicalProcessToken == token) {
      parent = context->activeLogicalProcessParent;
    } else if (token & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) {
      const uint64_t native = token & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG;
      auto found = context->scheduledProcessIndices.find(native);
      if (found != context->scheduledProcessIndices.end() &&
          found->second < context->scheduledProcesses.size()) {
        const auto &process = context->scheduledProcesses[found->second];
        if (process.token == native && process.instance)
          parent = process.parent;
      }
    } else {
      auto found = context->scheduledDesignTaskIndices.find(token);
      if (found != context->scheduledDesignTaskIndices.end() &&
          found->second < context->scheduledDesignTasks.size()) {
        const auto &task = context->scheduledDesignTasks[found->second];
        if (task.id == token && !task.terminated)
          parent = task.parent;
      }
    }
  }
  return parent ? makeThreadHandle(source->owner, parent) : nullptr;
}

// Separators inside an escaped identifier are part of the identifier (23.6).
size_t hierarchySeparator(std::string_view path) {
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
                        bool &isProtected) {
  isProtected = false;
  VPIFixedPropertyValue property{};
  if (!state)
    return false;
  talos_rt_status status = talos_rt_cached_vpi_fixed_property(
      state->context, cursor, vpiIsProtected, &property);
  if (status == TALOS_RT_EOF) {
    bool protectedStatement = false;
    talos_rt_status statementStatus =
        talos_rt_cached_vpi_statement_is_protected(state->context, cursor,
                                                   &protectedStatement);
    if (statementStatus == TALOS_RT_OK) {
      isProtected = protectedStatement;
      return true;
    }
    if (statementStatus != TALOS_RT_INVALID_HANDLE) {
      setError(state, "VPI statement protection lookup failed", vpiInternal);
      return false;
    }
    return true;
  }
  if (status != TALOS_RT_OK) {
    setError(state, "VPI protection image lookup failed", vpiInternal);
    return false;
  }
  isProtected = property.payload != 0;
  return true;
}

bool protectedNameIntermediate(VPIState *state, const std::string &name,
                               size_t stop = std::string_view::npos) {
  auto protectedPrefix = [&](size_t prefixSize) -> std::optional<bool> {
    if (prefixSize == 0 || prefixSize == name.size())
      return std::nullopt;
    talos_rt_design_cursor_v1 intermediate{};
    bool protectedParent = false;
    if (!lookup(state, name.substr(0, prefixSize), intermediate, nullptr,
                &protectedParent))
      return std::nullopt;
    if (!protectedParent) {
      bool isProtected = false;
      if (!fixedProtectionFor(state, intermediate, isProtected))
        return true;
      if (!isProtected)
        return false;
    }
    setError(state, "hierarchical lookup crosses a protected VPI scope",
             vpiError);
    return true;
  };
  std::string_view path(name);
  for (size_t first = 0; first < path.size();) {
    size_t separator = hierarchySeparator(path.substr(first));
    if (separator == std::string_view::npos)
      break;
    separator += first;
    if (separator >= stop)
      break;
    first = separator + 1;
    if (path[separator] == ':') {
      // Prefer the package spelling over a module with the same name.
      if (auto package = protectedPrefix(++first)) {
        if (*package)
          return true;
        continue;
      }
    }
    if (protectedPrefix(separator).value_or(false))
      return true;
  }
  return false;
}

vpiHandle makeHandle(VPIState *state, talos_rt_design_cursor_v1 cursor,
                     uint32_t exactVpiType = 0, bool statement = false,
                     bool classDefinitionOrigin = false,
                     bool inheritedProtection = false) {
  talos_rt_design_cursor_v1 matchOccurrence{}, subject{};
  auto matched =
      talos_rt_cached_vpi_matched_subject(state->context, cursor, &subject);
  if (matched == TALOS_RT_OK) {
    matchOccurrence = cursor;
    cursor = subject;
  } else if (matched != TALOS_RT_EOF) {
    setError(state, "invalid VPI sequence match subject", vpiInternal);
    return nullptr;
  }
  bool isProtected = false;
  if (!fixedProtectionFor(state, cursor, isProtected))
    return nullptr;
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::Object;
    handle->cursor = cursor;
    handle->matchOccurrence = matchOccurrence;
    handle->exactVpiType = exactVpiType;
    handle->statement = statement;
    handle->protectedObject = isProtected || inheritedProtection;
    handle->classDefinitionOrigin = classDefinitionOrigin;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI handle arena is out of memory", vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI handle", vpiInternal);
    return nullptr;
  }
}

void inheritExpressionContext(__vpiHandle &target, const __vpiHandle &source);

// Bind an immutable member declaration to a receiver only when the member
// needs an instance. Static members retain their independent lifetime.
vpiHandle makeRelatedHandle(__vpiHandle *source,
                            talos_rt_design_cursor_v1 target,
                            uint32_t targetType, bool statement = false) {
  uint32_t sourceType = source->exactVpiType;
  if (!sourceType)
    (void)talos_rt_cached_vpi_type(source->owner->context, source->cursor,
                                   &sourceType);
  vpiHandle result =
      makeHandle(source->owner, target, targetType, statement,
                 talos::runtime::hasClassDefinitionValueOrigin(
                     sourceType, source->classDefinitionOrigin, targetType));
  if (auto *handle = findHandle(result))
    inheritExpressionContext(*handle, *source);
  if (!result || !source->dynamicObject)
    return result;
  VPIClassMemberBinding member{};
  talos_rt_status status =
      talos_rt_cached_vpi_class_member(source->owner->context, target, &member);
  bool instanceMember = status == TALOS_RT_OK && !member.isStatic;
  if (status != TALOS_RT_OK && status != TALOS_RT_EOF) {
    source->owner->handles.erase(reinterpret_cast<uintptr_t>(result));
    setError(source->owner, "VPI class member binding is invalid", vpiInternal);
    return nullptr;
  }
  if (instanceMember || targetType == vpiConstraint ||
      targetType == vpiAttribute ||
      (sourceType == vpiAttribute && targetType == vpiOperation)) {
    auto *handle = findHandle(result);
    if (!handle)
      return nullptr;
    handle->dynamicObject = source->dynamicObject;
    handle->dynamicIdentity = source->dynamicIdentity;
    handle->frameActivation = source->frameActivation;
    handle->localDeclarationID = source->localDeclarationID;
    handle->allocationScheme = vpiDynamicScheme;
  }
  return result;
}

uint32_t semanticTypespecKind(VPIState *state,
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
void projectScalarBitTypespec(talos_rt_design_semantic_type_info_v1 &info) {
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
                             bool originalDefault = false) {
  talos_rt_design_semantic_type_info_v1 info{};
  if (!state || talos_rt_cached_design_semantic_type_info(
                    state->context, semanticCursor, &info) != TALOS_RT_OK)
    return nullptr;
  if (suppressDimension) {
    projectScalarBitTypespec(info);
    honorAlias = false;
  }
  if (honorAlias && info.alias_object.offset != 0) {
    uint32_t exactType = 0;
    if (talos_rt_cached_vpi_type(state->context, info.alias_object,
                                 &exactType) != TALOS_RT_OK)
      return nullptr;
    return makeHandle(state, info.alias_object, exactType);
  }
  uint32_t baseType = 0;
  const bool enumConstant =
      info.kind == TALOS_RT_DESIGN_SEMANTIC_ENUM &&
      info.identity_target.offset != 0 &&
      talos_rt_cached_vpi_type(state->context, base, &baseType) ==
          TALOS_RT_OK &&
      baseType == vpiConstant;
  if ((info.kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE ||
       enumConstant) &&
      info.identity_target.offset != 0) {
    uint32_t expectedType = info.kind == TALOS_RT_DESIGN_SEMANTIC_ENUM
                                ? vpiEnumTypespec
                                : vpiInterfaceTypespec;
    uint32_t exactType = 0;
    if (talos_rt_cached_vpi_type(state->context, info.identity_target,
                                 &exactType) != TALOS_RT_OK ||
        exactType != expectedType)
      return nullptr;
    return makeHandle(state, info.identity_target, exactType);
  }
  if (info.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS ||
      info.kind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX ||
      info.kind == TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE ||
      info.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS) {
    talos_rt_design_cursor_v1 canonical{};
    auto status = talos_rt_cached_vpi_semantic_class_typespec(
        state->context, semanticCursor, &canonical);
    if (status == TALOS_RT_OK)
      return makeHandle(state, canonical, vpiClassTypespec);
    if (status != TALOS_RT_EOF)
      return nullptr;
  }
  uint32_t exactType = info.public_vpi_kind;
  if (exactType == 0)
    return nullptr;
  bool isProtected = false;
  if (!fixedProtectionFor(state, base, isProtected))
    return nullptr;
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::Object;
    handle->form = VPIObjectForm::Typespec;
    handle->cursor = base;
    handle->semanticCursor = semanticCursor;
    handle->exactVpiType = exactType;
    handle->protectedObject = isProtected;
    handle->suppressSemanticAlias = !honorAlias;
    handle->suppressSemanticDimension = suppressDimension;
    handle->originalTypeDefault = originalDefault;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI typespec handle", vpiSystem);
    return nullptr;
  }
}

vpiHandle makeSemanticObjectHandle(VPIState *state, VPIObjectForm form,
                                   talos_rt_design_cursor_v1 base,
                                   talos_rt_design_cursor_v1 semanticCursor,
                                   uint32_t semanticEdge, uint32_t exactType,
                                   int64_t integralValue = 0) {
  bool isProtected = false;
  if (!fixedProtectionFor(state, base, isProtected))
    return nullptr;
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::Object;
    handle->form = form;
    handle->cursor = base;
    handle->semanticCursor = semanticCursor;
    handle->semanticEdge = semanticEdge;
    handle->exactVpiType = exactType;
    handle->integralValue = integralValue;
    handle->protectedObject = isProtected;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate derived VPI handle", vpiSystem);
    return nullptr;
  }
}

vpiHandle allocateCallbackHandle(VPIState *state, uint64_t callbackId) {
  TALOS_RT_TRY {
    auto node = state->handles.takeCallbackNode();
    if (node) {
      uintptr_t token = 0;
      if (!talos::runtime::allocateVPIHandleToken(nextHandleToken, token)) {
        setError(state, "VPI handle identifier space is exhausted", vpiSystem);
        return nullptr;
      }
      node.key() = token;
      node.mapped()->token = token;
      node.mapped()->form = VPIObjectForm::Design;
      node.mapped()->cursor.offset = callbackId;
      if (!state->handles.insertCallbackNode(std::move(node))) {
        setError(state, "VPI handle identifier collision", vpiInternal);
        return nullptr;
      }
      return reinterpret_cast<vpiHandle>(token);
    }
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::Callback;
    handle->cursor.offset = callbackId;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI callback handle arena is out of memory", vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI callback handle", vpiInternal);
    return nullptr;
  }
}

vpiHandle makeCallbackHandle(VPIState *state, uint64_t id, bool alias = false) {
  auto &callback = state->callbacks.at(id);
  vpiHandle handle = allocateCallbackHandle(state, id);
  if (!handle)
    return nullptr;
  const auto token = reinterpret_cast<uintptr_t>(handle);
  if (alias) {
    TALOS_RT_TRY { callback.aliasTokens.push_back(token); }
    TALOS_RT_CATCH_ALL {
      state->handles.recycleCallback(token);
      setError(state, "could not retain callback iterator alias", vpiSystem);
      return nullptr;
    }
  } else
    callback.primaryToken = token;
  return handle;
}

vpiHandle makeValueChangeCallbackHandle(VPIState *state, uint64_t callbackId,
                                        bool alias = false) {
  auto result = allocateCallbackHandle(state, callbackId);
  if (!result)
    return nullptr;
  const uintptr_t token = reinterpret_cast<uintptr_t>(result);
  state->handles.lookup(token)->form = VPIObjectForm::ValueChangeCallback;
  if (alias) {
    TALOS_RT_TRY {
      state->valueChanges.find(callbackId)->aliasTokens.push_back(token);
    }
    TALOS_RT_CATCH_ALL {
      state->handles.recycleCallback(token);
      setError(state, "could not retain callback iterator alias", vpiSystem);
      return nullptr;
    }
  }
  return result;
}

vpiHandle makeSystemTfHandle(VPIState *state, uint64_t systemTfId) {
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::SystemTf;
    handle->cursor.offset = systemTfId;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI system task/function handle arena is out of memory",
             vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI system task/function handle",
             vpiInternal);
    return nullptr;
  }
}

vpiHandle
makeInterModPathHandle(VPIState *state,
                       const std::vector<VPIInterModPathEndpoint> &endpoints) {
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::InterModPath;
    handle->interModPathEndpoints = endpoints;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI intermodule-path handle arena is out of memory",
             vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI intermodule-path handle",
             vpiInternal);
    return nullptr;
  }
}

vpiHandle makeTimeQueueHandle(VPIState *state, uint64_t scheduledTime) {
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::TimeQueue;
    handle->cursor.offset = scheduledTime;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI time-queue handle arena is out of memory", vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI time-queue handle", vpiInternal);
    return nullptr;
  }
}

VPICallback *findCallback(__vpiHandle *handle) {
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

VPISystemTf *findSystemTf(__vpiHandle *handle) {
  if (!handle || handle->kind != VPIHandleKind::SystemTf)
    return nullptr;
  auto found = handle->owner->systemTfs.find(handle->cursor.offset);
  return found == handle->owner->systemTfs.end() ? nullptr : &found->second;
}

bool isLifecycleReason(PLI_INT32 reason) {
  return reason == cbEndOfCompile || reason == cbStartOfSimulation ||
         reason == cbEndOfSimulation;
}

/// IEEE 1800-2023 38.36.3 action reasons delivered when an error occurs.
bool isErrorActionReason(PLI_INT32 reason) {
  return reason == cbError || reason == cbPLIError;
}

/// IEEE 1800-2023 38.36.3 feature reasons. Reset callbacks bracket $reset (the
/// executable runs again: cbStartOfReset before, cbEndOfReset in the new run);
/// interactive callbacks bracket $stop, which ends a batch simulation, and a
/// $reset with a zero stop_value; cbInteractiveScopeChange follows $scope and
/// vpi_control(vpiSetInteractiveScope). Without $save/$restart, the save and
/// restart callbacks are accepted and never occur; cbUnresolvedSystf occurs
/// at the end of compile for each user-defined system task the source calls
/// and no startup routine registered. Deviation: since $reset runs the
/// executable again, the new run has only the callbacks its startup routines
/// register, and application state starts over too.
bool isFeatureReason(PLI_INT32 reason) {
  switch (reason) {
  case cbStartOfSave:
  case cbEndOfSave:
  case cbStartOfRestart:
  case cbEndOfRestart:
  case cbStartOfReset:
  case cbEndOfReset:
  case cbEnterInteractive:
  case cbExitInteractive:
  case cbInteractiveScopeChange:
  case cbUnresolvedSystf:
    return true;
  default:
    return false;
  }
}

/// Keeps the per-reason counts that let cold runtime hooks skip work when no
/// callback of their reason is registered.
void noteCountedCallback(VPIState *state, PLI_INT32 reason, bool added) {
  uint32_t *count = reason == cbError      ? &state->runTimeErrorCallbacks
                    : reason == cbPLIError ? &state->pliErrorCallbacks
                    : reason == cbInteractiveScopeChange
                        ? &state->scopeChangeCallbacks
                        : nullptr;
  if (count && (added || *count != 0))
    *count = added ? *count + 1 : *count - 1;
}

bool observesRunningState(const VPIState *state, PLI_INT32 reason) {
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
  case cbNextSimTime:
  case cbAtStartOfSimTime:
    return true;
  default:
    return false;
  }
}

#if TALOS_RT_VPI_SIGNALS
// Signals that arrived for cbSignal callbacks, bit `signal - 1` per signal.
// The handler only sets bits, which is async-signal-safe for a lock-free atomic;
// the callbacks run later on the simulation thread at the start of the next
// time slot the scheduler processes (38.36.3: "proceed to a safe point (if
// possible)"); a native clock loop hands control back for them
// (talos_rt_v1_scheduler_handoff_pending), and the end of the simulation is
// the last such point. A zero-delay loop that never ends its slot never
// reaches one.
std::atomic<uint64_t> pendingVPISignals{0};
static_assert(std::atomic<uint64_t>::is_always_lock_free);
// Signal actions are per process: one VPI state at a time may watch them.
std::atomic<VPIState *> signalOwner{nullptr};

constexpr uint64_t signalBit(int signal) { return uint64_t{1} << (signal - 1); }

extern "C" void talosVPISignalHandler(int signal) {
  if (signal >= 1 && signal <= 64)
    pendingVPISignals.fetch_or(signalBit(signal), std::memory_order_relaxed);
}
#endif

void refreshTimeCallbackDeadline(VPIState *state) {
  state->context->nextVPITimeCallback =
      state->timeCallbacks.empty()
          ? std::nullopt
          : std::optional<uint64_t>(std::get<0>(*state->timeCallbacks.begin()));
#if TALOS_RT_VPI_SIGNALS
  // Signals still to deliver keep the current slot's dispatch due.
  if (state->eventCallbackDemand &&
      (state->valueChanges.pendingCount() ||
       pendingVPISignals.load(std::memory_order_relaxed) != 0))
    state->context->nextVPITimeCallback = state->context->schedulerTime;
#else
  if (state->eventCallbackDemand)
    state->context->nextVPITimeCallback = state->context->schedulerTime;
#endif
}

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

/// Keeps kVPIHandoffSlotHook: a generated clock loop asks VPI after each step
/// while a signal is watched or a synchronization point is due now. A point
/// made due inside a step comes from a VPI call, which refreshes this; one
/// that falls due as time advances is the loop's runtime deadline
/// (nextPeriodicRuntimeDeadlineUnlocked), where the loop hands back anyway.
void refreshVPIHandoffHook(talos_rt_context *context) {
  if ((context->preponedSlotHooks & kVPISignalSlotHook) ||
      (context->nextVPISyncCallback &&
       *context->nextVPISyncCallback <= context->schedulerTime))
    context->preponedSlotHooks |= kVPIHandoffSlotHook;
  else
    context->preponedSlotHooks &= ~kVPIHandoffSlotHook;
}

#if TALOS_RT_VPI_SIGNALS
/// Installs the handler for the first cbSignal callback on a signal.
bool watchSignal(VPIState *state, int signal) {
  VPIState::SignalWatch &watch = state->signalWatches[signal];
  if (watch.callbacks == 0) {
    VPIState *owner = nullptr;
    if (state->watchedSignals == 0 &&
        !signalOwner.compare_exchange_strong(owner, state))
      return false;
    struct sigaction action {};
    action.sa_handler = talosVPISignalHandler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    if (sigaction(signal, &action, &watch.previous) != 0) {
      if (state->watchedSignals == 0)
        signalOwner.store(nullptr);
      return false;
    }
    if (state->watchedSignals++ == 0) {
      ContextMutexLock lock(state->context);
      state->context->preponedSlotHooks |= kVPISignalSlotHook;
      refreshVPIHandoffHook(state->context);
    }
  }
  ++watch.callbacks;
  refreshCallbackIngress(state);
  return true;
}

/// Puts back (or reinstalls) the actions of every watched signal, around a
/// $reset that runs the executable again: exec would turn the handler into
/// the default action and lose an inherited "ignore" (D.8).
void setWatchedSignalActions(VPIState *state, bool watching) {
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

/// Restores the signal's earlier action once its last callback goes.
void unwatchSignal(VPIState *state, int signal) {
  if (signal < 1 || signal > 64)
    return;
  VPIState::SignalWatch &watch = state->signalWatches[signal];
  if (watch.callbacks == 0 || --watch.callbacks != 0)
    return;
  (void)sigaction(signal, &watch.previous, nullptr);
  pendingVPISignals.fetch_and(~signalBit(signal), std::memory_order_relaxed);
  if (--state->watchedSignals == 0) {
    {
      ContextMutexLock lock(state->context);
      state->context->preponedSlotHooks &= ~kVPISignalSlotHook;
      refreshVPIHandoffHook(state->context);
    }
    signalOwner.store(nullptr);
  }
  refreshCallbackIngress(state);
}

/// Delivers the cbSignal callbacks of the signals that arrived (38.36.3), in
/// signal order and then registration order. Callbacks registered during the
/// delivery wait for a later one. A callback that ends the simulation does not
/// end the delivery: the signals already taken have no later safe point.
talos_rt_status deliverPendingSignals(VPIState *state) {
  talos_rt_context *context = state->context;
  if (!state->eventCallbackDemand)
    return TALOS_RT_OK;
  if (state->valueChanges.pendingCount() && !deliverValueChanges(state, true))
    return context->schedulerStatus;
  if (state->watchedSignals == 0 ||
      pendingVPISignals.load(std::memory_order_relaxed) == 0)
    return TALOS_RT_OK;
  std::vector<uint64_t> scheduled;
  TALOS_RT_TRY { scheduled = state->callbackOrder; }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not snapshot VPI callbacks", vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  uint64_t signals = pendingVPISignals.exchange(0, std::memory_order_acq_rel);
  refreshTimeCallbackDeadline(state);
  for (int signal = 1; signal <= 64; ++signal) {
    if ((signals & signalBit(signal)) == 0)
      continue;
    for (uint64_t id : scheduled) {
      auto found = state->callbacks.find(id);
      if (found == state->callbacks.end() ||
          found->second.reason != cbSignal || found->second.index != signal)
        continue;
      s_cb_data invocation{};
      invocation.reason = cbSignal;
      invocation.cb_rtn = found->second.routine;
      invocation.user_data = found->second.userData;
      invocation.index = signal;
      ++state->callbackDepth;
      context->vpiTimeCallbackActive = true;
      talos_rt_status status = TALOS_RT_OK;
      {
        ManagedRunHoldPause pause;
        ApplicationCallback running(state);
        TALOS_RT_TRY { (void)invocation.cb_rtn(&invocation); }
        TALOS_RT_CATCH_ALL {
          setError(state, "VPI callback raised an exception", vpiInternal);
          status = TALOS_RT_FATAL;
        }
      }
      context->vpiTimeCallbackActive = false;
      runPendingReset(state);
      --state->callbackDepth;
      if (status != TALOS_RT_OK || context->destroyPending)
        return status;
    }
  }
  return TALOS_RT_OK;
}
#endif

/// IEEE 1800-2023 4.10 Table 4-1: cbNBASynch runs in Pre-NBA, cbReadWriteSynch
/// in "Pre-NBA or Post-NBA", cbAtEndOfSimTime in Pre-Postponed and
/// cbReadOnlySynch in Postponed. 38.36.2 leaves the choice open for
/// cbReadWriteSynch ("This time may be before or after nonblocking assignment
/// events have been processed"). It runs in Post-NBA here, "after the events
/// in the NBA region are evaluated" (4.4.3.4), which 4.5 reaches only once
/// Active, Inactive, Pre-NBA and NBA are all empty: the design has settled
/// for this pass, as cocotb's ReadWrite trigger expects ("all HDL will have
/// executed for the time step"). A ReadWrite callback that writes therefore
/// wins over the nonblocking assignments the design performed in the pass.
std::optional<uint32_t> syncCallbackStage(PLI_INT32 reason) {
  switch (reason) {
  case cbNBASynch:
    return TALOS_RT_VPI_SYNC_PRE_NBA;
  case cbReadWriteSynch:
    return TALOS_RT_VPI_SYNC_POST_NBA;
  case cbAtEndOfSimTime:
    return TALOS_RT_VPI_SYNC_END_TIME;
  case cbReadOnlySynch:
    return TALOS_RT_VPI_SYNC_READ_ONLY;
  default:
    return std::nullopt;
  }
}

/// Whether a put scheduled with a delay mode is due by `now`.
bool scheduledPutDue(const VPIState *state, uint64_t now) {
  return !state->scheduledPutQueue.empty() &&
         state->scheduledPutQueue.begin()->first <= now;
}

/// The earliest synchronization point: a synchronization callback, or a
/// scheduled put, which lands where the Pre-NBA callbacks run (see
/// applyScheduledPuts).
void refreshSyncCallbackDeadline(VPIState *state) {
  std::optional<uint64_t> next;
  if (!state->syncCallbacks.empty())
    next = std::get<0>(*state->syncCallbacks.begin());
  if (!state->scheduledPutQueue.empty() &&
      (!next || state->scheduledPutQueue.begin()->first < *next))
    next = state->scheduledPutQueue.begin()->first;
  state->context->nextVPISyncCallback = next;
  refreshVPIHandoffHook(state->context);
}

void acquireObservationDemand(VPIState *state, PLI_INT32 reason) {
  if (!state || !observesRunningState(state, reason))
    return;
  if (++state->runtimeObserverCallbacks != 1)
    return;
  ContextMutexLock lock(state->context);
  talos_rt_aot_observation_demand_changed_unlocked(state->context, true);
}

void releaseObservationDemand(VPIState *state, PLI_INT32 reason) {
  if (!state || !observesRunningState(state, reason) ||
      state->runtimeObserverCallbacks == 0)
    return;
  if (--state->runtimeObserverCallbacks != 0)
    return;
  ContextMutexLock lock(state->context);
  talos_rt_aot_observation_demand_changed_unlocked(state->context, false);
}

/// Runs the reset vpi_control(vpiReset) requested (IEEE 1800-2023 38.4). On
/// success the executable runs again and this does not return.
void performPendingReset(VPIState *state) noexcept {
  VPIState::PendingReset reset = *state->pendingReset;
  state->pendingReset.reset();
  refreshCallbackIngress(state);
  TALOS_RT_TRY {
    (void)talos_rt_reset_to_time_zero(
        state->context, std::to_string(reset.value), reset.interactive);
  }
  TALOS_RT_CATCH_ALL {}
  // Only an executable that cannot run again gets here: the run carries on
  // or ends with a run-time error (20.10), not as if it had finished.
  setError(state, "VPI reset could not restart the simulation");
  std::fputs("error: vpi_control(vpiReset) could not restart the simulation\n",
             stderr);
  (void)talos_rt_v1_scheduler_error(state->context);
}

/// A reset requested from a callback runs once the outermost callback
/// returns; one requested from an imported task or function waits for the
/// scheduler (talos_rt_vpi_termination_reached), even if a callback that the
/// same call triggered returns first.
void runPendingClientReturn(VPIState *state) noexcept {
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
                                  vpiHandle object = nullptr) {
  // A fixed frontier makes registration from a callback eligible only for a
  // later event. Each record is looked up again immediately before invocation
  // so removing a callback that has not run yet suppresses it safely.
  std::vector<uint64_t> scheduled;
  TALOS_RT_TRY { scheduled = state->callbackOrder; }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not snapshot VPI callbacks", vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  talos_rt_status status = TALOS_RT_OK;
  ++state->callbackDepth;
  for (uint64_t id : scheduled) {
    auto found = state->callbacks.find(id);
    if (found == state->callbacks.end() || found->second.reason != reason)
      continue;
    auto routine = found->second.routine;
    auto *userData = found->second.userData;
    s_cb_data invocation{};
    invocation.reason = reason;
    invocation.cb_rtn = routine;
    invocation.obj = object;
    invocation.user_data = userData;
    ManagedRunHoldPause pause;
    {
      ApplicationCallback running(state);
      TALOS_RT_TRY { (void)routine(&invocation); }
      TALOS_RT_CATCH_ALL {
        setError(state, "VPI callback raised an exception", vpiInternal);
        status = TALOS_RT_FATAL;
      }
    }
    runPendingReset(state);
  }
  --state->callbackDepth;
  return status;
}

/// Delivers feature callbacks (38.36.3) as if no application VPI call were
/// active, also when an application's vpi_control causes them: their own VPI
/// calls report their own errors (and deliver cbPLIError when they fail), and
/// the error status of the call in progress is the same afterwards.
talos_rt_status dispatchOutsideCall(VPIState *state, PLI_INT32 reason,
                                    vpiHandle object = nullptr) noexcept {
  const uint32_t depth = state->callDepth;
  const int level = state->errorLevel;
  std::string message;
  std::string code;
  TALOS_RT_TRY {
    message = state->errorMessage;
    code = state->errorCode;
  }
  TALOS_RT_CATCH_ALL {}
  state->callDepth = 0;
  talos_rt_status status = dispatchLifecycle(state, reason, object);
  state->callDepth = depth;
  state->errorLevel = level;
  state->errorMessage = std::move(message);
  state->errorCode = std::move(code);
  return status;
}

/// D.8 and 20.2 in a batch run: interactive mode is entered and left at once.
/// A $stop during that delivery does not enter it again.
void deliverInteractive(VPIState *state) noexcept {
  state->interactive = true;
  (void)dispatchOutsideCall(state, cbEnterInteractive);
  (void)dispatchOutsideCall(state, cbExitInteractive);
  state->interactive = false;
}

/// Delivers the cbError or cbPLIError callbacks registered before delivery
/// starts. Each sees the error through vpi_chk_error (restored before every
/// callback, since a callback's own VPI calls reset it), and the error stays
/// current afterwards for the application that made the failing call.
void deliverErrorCallbacks(VPIState *state, PLI_INT32 reason) noexcept {
  struct Delivery {
    VPIState *state;
    explicit Delivery(VPIState *state) : state(state) {
      state->deliveringErrorCallbacks = true;
      ++state->callbackDepth;
    }
    ~Delivery() {
      --state->callbackDepth;
      state->deliveringErrorCallbacks = false;
    }
  };
  TALOS_RT_TRY {
    std::vector<uint64_t> scheduled = state->callbackOrder;
    const std::string message = state->errorMessage;
    const std::string code = state->errorCode;
    const int level = state->errorLevel;
    Delivery delivery(state);
    for (uint64_t id : scheduled) {
      auto found = state->callbacks.find(id);
      if (found == state->callbacks.end() || found->second.reason != reason)
        continue;
      state->errorMessage = message;
      state->errorCode = code;
      state->errorLevel = level;
      s_cb_data invocation{};
      invocation.reason = reason;
      invocation.cb_rtn = found->second.routine;
      invocation.user_data = found->second.userData;
      ManagedRunHoldPause pause;
      {
        ApplicationCallback running(state);
        TALOS_RT_TRY { (void)invocation.cb_rtn(&invocation); }
        TALOS_RT_CATCH_ALL {}
      }
      runPendingReset(state);
    }
    state->errorMessage = message;
    state->errorCode = code;
    state->errorLevel = level;
  }
  TALOS_RT_CATCH_ALL {}
}

void eraseCallback(VPIState *state, uint64_t id) {
  auto found = state->callbacks.find(id);
  if (found == state->callbacks.end())
    return;
  const PLI_INT32 reason = found->second.reason;
#if TALOS_RT_VPI_SIGNALS
  if (reason == cbSignal)
    unwatchSignal(state, found->second.index);
#endif
  if (reason == cbNextSimTime || reason == cbAtStartOfSimTime ||
      reason == cbAfterDelay) {
    if (reason == cbNextSimTime) {
      state->nextTimeCallbacks.erase({found->second.dueTime, id});
      if (state->nextTimeCallbacks.empty())
        state->context->preponedSlotHooks &= ~kVPINextTimeSlotHook;
    }
    state->timeCallbacks.erase(
        {found->second.dueTime, reason == cbAfterDelay, id});
    refreshTimeCallbackDeadline(state);
  } else if (std::optional<uint32_t> stage = syncCallbackStage(reason)) {
    state->syncCallbacks.erase({found->second.dueTime, *stage, id});
    refreshSyncCallbackDeadline(state);
  }
  // Release only this registration's tokens. Clients can keep arbitrarily
  // many unrelated signal handles across recurring time callbacks.
  for (uintptr_t alias : found->second.aliasTokens)
    state->handles.recycleCallback(alias);
  if (found->second.primaryToken)
    state->handles.recycleCallback(found->second.primaryToken);
  if (found->second.ownsObservationDemand)
    releaseObservationDemand(state, reason);
  state->callbacks.erase(found);
  auto order = std::lower_bound(state->callbackOrder.begin(),
                                state->callbackOrder.end(), id);
  if (order != state->callbackOrder.end() && *order == id)
    state->callbackOrder.erase(order);
  noteCountedCallback(state, reason, false);
}

PLI_INT32 removeCallbackHandle(VPIState *state, __vpiHandle *handle) {
  if (!state || !handle || handle->owner != state ||
      handle->kind != VPIHandleKind::Callback) {
    setError(state, "invalid VPI callback handle");
    return 0;
  }
  if (handle->form == VPIObjectForm::ValueChangeCallback)
    return removeValueChangeCallback(state, handle);
  if (state->callbacks.find(handle->cursor.offset) == state->callbacks.end()) {
    setError(state, "VPI callback was already removed");
    return 0;
  }
  eraseCallback(state, handle->cursor.offset);
  return 1;
}

bool infoFor(__vpiHandle *handle, talos_rt_design_info_v1 &info) {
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

bool frameLocalInfo(__vpiHandle *handle, talos_rt_design_info_v1 &info) {
  return (handle->form == VPIObjectForm::Design ||
          handle->form == VPIObjectForm::Indexed) &&
         infoFor(handle, info) &&
         (info.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL) != 0;
}

enum class VPIValueShape { Neither, Scalar, Vector };

PLI_INT32 vpiTypeForHandle(__vpiHandle *handle);
bool semanticCursorFor(__vpiHandle *handle, talos_rt_design_cursor_v1 &cursor);
bool semanticTypeInfo(__vpiHandle *handle, talos_rt_design_cursor_v1 cursor,
                      talos_rt_design_semantic_type_info_v1 &info);
bool semanticEdge(__vpiHandle *handle, talos_rt_design_cursor_v1 cursor,
                  uint32_t ordinal,
                  talos_rt_design_semantic_type_edge_v1 &edge);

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

const talos::reflection::VPIValuePolicyDescriptor *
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
  if (talos_rt_cached_vpi_relation_range(handle->owner->context, handle->cursor,
                                         vpiActual, false,
                                         &range) != TALOS_RT_OK ||
      range.count != 1 ||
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

bool isAssertionLocal(const talos_rt_design_info_v1 &info) {
  return info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
         (info.capabilities & TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL) != 0;
}

const char *unavailableVariableValue(const talos_rt_design_info_v1 &info) {
  if (isAssertionLocal(info))
    return "assertion local declaration has no accessible value";
  if (isSourceClassProperty(info))
    return "lexical generic class property has no elaborated value";
  return nullptr;
}

bool rejectUnavailableVariableValue(__vpiHandle *handle) {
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

bool isUnresolvedTypeAlias(__vpiHandle *handle) {
  if (handle->form != VPIObjectForm::Design)
    return false;
  talos_rt_design_info_v1 info{};
  return infoFor(handle, info) &&
         (info.capabilities & TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_ALIAS) != 0;
}

uint32_t sourceInheritanceCapabilities(__vpiHandle *handle) {
  if (handle->form != VPIObjectForm::Design || handle->statement)
    return 0;
  talos_rt_design_info_v1 info{};
  return infoFor(handle, info) &&
                 info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT
             ? info.capabilities
             : 0;
}

bool rejectUnavailableInheritanceRelation(__vpiHandle *handle,
                                          uint32_t selector, bool iterate) {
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

bool rejectUnresolvedParameterQuery(__vpiHandle *handle) {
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

// IEEE 1800-2023 37.17 detail 11 and 37.26 detail 1: whole unpacked arrays,
// structures and unions have no value property. Inspect the physical root
// shape independently of the exact VPI kind.
bool isWholeUnpackedAggregate(const talos_rt_design_type_info_v1 &type) {
  return (type.flags & TALOS_RT_DESIGN_TYPE_PACKED) == 0 &&
         (type.kind == TALOS_RT_DESIGN_TYPE_ARRAY ||
          type.kind == TALOS_RT_DESIGN_TYPE_STRUCT ||
          type.kind == TALOS_RT_DESIGN_TYPE_UNION);
}

bool valueRequirementsSatisfied(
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

bool resolveObjectTypeValueFormat(__vpiHandle *handle,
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

PLI_INT32 vpiTypeForHandle(VPIHandleKind kind) {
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

PLI_INT32 vpiTypeForHandle(__vpiHandle *handle) {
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
propertyFor(__vpiHandle *handle, PLI_INT32 property) {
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
talos_rt_status
optionalPropertyFor(__vpiHandle *handle,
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

bool fixedPropertyFor(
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

bool indexedImagePropertyFor(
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

bool allowProtectedSource(__vpiHandle *handle, const char *operation) {
  if (!handle || !handle->protectedObject)
    return true;
  (void)operation;
  setError(handle->owner, "operation is denied for a protected VPI object",
           vpiError);
  return false;
}

int exactTypeFor(VPIState *state, talos_rt_design_cursor_v1 cursor,
                 uint32_t fallbackKind) {
  uint32_t exact = 0;
  if (talos_rt_cached_vpi_type(state->context, cursor, &exact) == TALOS_RT_OK)
    return static_cast<int>(exact);
  return vpiTypeFor(fallbackKind);
}

bool nameFor(__vpiHandle *handle, std::string &name, bool localMember = false) {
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

struct VPIObjectTimeScale {
  int32_t timeUnit;
  int32_t timePrecision;
};

std::optional<VPIObjectTimeScale> timeScopeFor(__vpiHandle *handle) {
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

bool globalTimeExponent(VPIState *state, int32_t &exponent) {
  if (!state || !state->context || !state->context->execution) {
    setError(state, "simulation time metadata is unavailable", vpiNotice);
    return false;
  }
  exponent = state->context->execution->dpi_time_precision;
  return true;
}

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

bool fullNameForStatement(__vpiHandle *handle, std::string &name) {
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
findMatchingDesignObject(VPIState *state, talos_rt_design_cursor_v1 cursor,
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

struct StatementNameMatch {
  talos_rt_design_cursor_v1 cursor;
  uint32_t type;
  bool protectedParent;
};

// Follow only the scoped statements owned by this exact scope. Containment
// can introduce extra named components, such as an assertion label.
std::optional<StatementNameMatch>
lookupStatementPath(VPIState *state, talos_rt_design_cursor_v1 owner,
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

bool designLookupByName(VPIState *state, std::string_view name,
                        talos_rt_design_cursor_v1 &cursor) {
  return talos_rt_cached_design_lookup(
             state->context, reinterpret_cast<const uint8_t *>(name.data()),
             name.size(), &cursor) == TALOS_RT_OK;
}

bool lookup(VPIState *state, const std::string &name,
            talos_rt_design_cursor_v1 &cursor, size_t *statementStart,
            bool *protectedParent) {
  if (statementStart)
    *statementStart = std::string_view::npos;
  if (protectedParent)
    *protectedParent = false;
  if (designLookupByName(state, name, cursor))
    return true;
  if (talos::reflection::isVPICompilationUnitName(name))
    return false;
  std::string_view path(name);
  talos_rt_design_cursor_v1 owner{};
  size_t suffix = 0;
  // Find the indexed lexical ancestor. Subsequent names are resolved from its
  // internal scope inventory, with no additional name-index rows.
  for (size_t first = 0; first < path.size();) {
    size_t separator = hierarchySeparator(path.substr(first));
    if (separator == std::string_view::npos)
      break;
    separator += first;
    bool namespaceSeparator = path[separator] == ':';
    first = separator + (namespaceSeparator ? 2 : 1);
    talos_rt_design_cursor_v1 candidate{};
    if (!(namespaceSeparator &&
          designLookupByName(state, path.substr(0, first), candidate))) {
      if (!designLookupByName(state, path.substr(0, separator), candidate))
        break;
      if (namespaceSeparator) {
        uint32_t type = 0;
        if (talos_rt_cached_vpi_type(state->context, candidate, &type) !=
                TALOS_RT_OK ||
            (type != vpiPackage && type != vpiClassDefn &&
             type != vpiClassTypespec))
          return false;
      }
    }
    owner = candidate;
    suffix = first;
  }
  if (!owner.offset)
    return false;
  auto match = lookupStatementPath(state, owner, false, path.substr(suffix));
  if (!match)
    return false;
  cursor = match->cursor;
  if (statementStart)
    *statementStart = suffix;
  if (protectedParent)
    *protectedParent = match->protectedParent;
  return true;
}

bool statementScopeAllowsLookup(__vpiHandle *scope) {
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

bool isTypespecVPIKind(uint32_t type) {
  const auto *descriptor = talos::reflection::findVPIObjectKind(type);
  return descriptor && (descriptor->families &
                        talos::reflection::vpiFamilyMask(
                            talos::reflection::VPIObjectFamily::Typespec)) != 0;
}

bool isVariableVPIKind(uint32_t type) {
  const auto *descriptor = talos::reflection::findVPIObjectKind(type);
  return descriptor && (descriptor->families &
                        talos::reflection::vpiFamilyMask(
                            talos::reflection::VPIObjectFamily::Variable)) != 0;
}

bool isSemanticObjectForm(VPIObjectForm form) {
  return form == VPIObjectForm::Typespec ||
         form == VPIObjectForm::TypespecMember ||
         form == VPIObjectForm::Range ||
         form == VPIObjectForm::IntegralConstant;
}

bool semanticCursorFor(__vpiHandle *handle, talos_rt_design_cursor_v1 &cursor) {
  if (handle->form != VPIObjectForm::Design) {
    cursor = handle->semanticCursor;
    return cursor.offset != 0;
  }
  return talos_rt_cached_design_semantic_root(
             handle->owner->context, handle->cursor, &cursor) == TALOS_RT_OK;
}

bool semanticTypeInfo(__vpiHandle *handle, talos_rt_design_cursor_v1 cursor,
                      talos_rt_design_semantic_type_info_v1 &info) {
  if (talos_rt_cached_design_semantic_type_info(handle->owner->context, cursor,
                                                &info) == TALOS_RT_OK) {
    if (handle->suppressSemanticDimension &&
        cursor.offset == handle->semanticCursor.offset)
      projectScalarBitTypespec(info);
    return true;
  }
  setError(handle->owner, "VPI semantic type metadata lookup failed",
           vpiInternal);
  return false;
}

bool semanticEdge(__vpiHandle *handle, talos_rt_design_cursor_v1 cursor,
                  uint32_t ordinal,
                  talos_rt_design_semantic_type_edge_v1 &edge) {
  if (talos_rt_cached_design_semantic_type_edge(handle->owner->context, cursor,
                                                ordinal, &edge) == TALOS_RT_OK)
    return true;
  setError(handle->owner, "VPI semantic type edge lookup failed", vpiInternal);
  return false;
}

bool semanticElement(__vpiHandle *handle, talos_rt_design_cursor_v1 cursor,
                     talos_rt_design_cursor_v1 &element) {
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(handle, cursor, info))
    return false;
  for (uint32_t ordinal = 0; ordinal != info.edge_count; ++ordinal) {
    talos_rt_design_semantic_type_edge_v1 edge{};
    if (!semanticEdge(handle, cursor, ordinal, edge))
      return false;
    if (edge.role == TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT) {
      element = edge.child;
      return true;
    }
  }
  return false;
}

bool sourceIndexOrdinal(int64_t left, int64_t right, int64_t index,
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
                               uint64_t &count) {
  count = 1;
  for (;;) {
    talos_rt_design_type_info_v1 type{};
    if (cursor.offset == 0 ||
        talos_rt_cached_design_type_info(handle->owner->context, cursor,
                                         &type) != TALOS_RT_OK)
      return false;
    if (type.kind != TALOS_RT_DESIGN_TYPE_ARRAY ||
        (type.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0)
      return true;
    uint64_t ordinal = 0, extent = 0;
    if (!sourceIndexOrdinal(type.range_left, type.range_right, type.range_left,
                            ordinal, extent) ||
        extent > UINT64_MAX / count)
      return false;
    count *= extent;
    cursor = type.element_type;
  }
}

bool physicalTypeInfo(__vpiHandle *handle, talos_rt_design_type_info_v1 &type) {
  talos_rt_design_info_v1 info{};
  if (!infoFor(handle, info))
    return false;
  if (info.type_offset == 0 ||
      talos_rt_cached_design_type_info(
          handle->owner->context, {info.type_offset}, &type) != TALOS_RT_OK) {
    setError(handle->owner, "design type metadata lookup failed", vpiInternal);
    return false;
  }
  return true;
}

bool physicalUnpackedArrayDimensions(__vpiHandle *handle,
                                     uint32_t &dimensions) {
  talos_rt_design_info_v1 info{};
  if (!infoFor(handle, info))
    return false;
  dimensions = 0;
  talos_rt_design_cursor_v1 cursor{info.type_offset};
  for (;;) {
    talos_rt_design_type_info_v1 type{};
    if (cursor.offset == 0 ||
        talos_rt_cached_design_type_info(handle->owner->context, cursor,
                                         &type) != TALOS_RT_OK) {
      setError(handle->owner, "design type metadata lookup failed",
               vpiInternal);
      return false;
    }
    if (type.kind != TALOS_RT_DESIGN_TYPE_ARRAY ||
        (type.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0)
      return true;
    if (dimensions == UINT32_MAX) {
      setError(handle->owner, "physical array dimension count exceeds ABI",
               vpiInternal);
      return false;
    }
    ++dimensions;
    cursor = type.element_type;
  }
}

bool supportsPackedBitSelect(__vpiHandle *handle,
                             talos_rt_design_cursor_v1 semantic,
                             uint32_t exactType) {
  if (semantic.offset == 0) {
    switch (exactType) {
    case vpiByteVar:
    case vpiShortIntVar:
    case vpiIntVar:
    case vpiLongIntVar:
    case vpiIntegerVar:
    case vpiTimeVar:
    case vpiBitVar:
    case vpiReg:
    case vpiStructVar:
    case vpiUnionVar:
    case vpiEnumVar:
    case vpiPackedArrayVar:
    case vpiNet:
    case vpiByteNet:
    case vpiShortIntNet:
    case vpiIntNet:
    case vpiLongIntNet:
    case vpiIntegerNet:
    case vpiTimeNet:
    case vpiBitNet:
    case vpiStructNet:
    case vpiUnionNet:
    case vpiEnumNet:
    case vpiPackedArrayNet:
    case vpiInterconnectNet:
    case vpiPort:
      return true;
    default:
      return false;
    }
  }
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(handle, semantic, info))
    return false;
  switch (info.kind) {
  case TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL:
  case TALOS_RT_DESIGN_SEMANTIC_BIT:
  case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
  case TALOS_RT_DESIGN_SEMANTIC_REG:
  case TALOS_RT_DESIGN_SEMANTIC_BYTE:
  case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
  case TALOS_RT_DESIGN_SEMANTIC_INT:
  case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
  case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
  case TALOS_RT_DESIGN_SEMANTIC_ENUM:
  case TALOS_RT_DESIGN_SEMANTIC_TIME:
  case TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY:
  case TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT:
  case TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION:
  case TALOS_RT_DESIGN_SEMANTIC_PACKED_OPEN_ARRAY:
    return true;
  default:
    return false;
  }
}

bool isIndexedArrayMember(const __vpiHandle *handle) {
  if (handle->form == VPIObjectForm::SnapshotValue)
    return !handle->snapshot->indexExpression && handle->snapshot->parent &&
           handle->snapshot->parent->array &&
           handle->snapshot->parent->exactType == vpiRegArray;
  if (handle->form == VPIObjectForm::Indexed)
    return !handle->selectionSteps.empty() &&
           handle->selectionSteps.back().arrayDimension &&
           !handle->selectionSteps.back().packed;
  if (handle->form != VPIObjectForm::Design)
    return false;
  VPIArrayMemberInfo member{};
  return talos_rt_cached_vpi_array_member(
             handle->owner->context, handle->cursor, &member) == TALOS_RT_OK;
}

bool isIndexedPackedArrayMember(const __vpiHandle *handle,
                                uint32_t objectType) {
  if (handle->form == VPIObjectForm::SnapshotValue)
    return handle->snapshot->parent && handle->snapshot->parent->array &&
           handle->snapshot->parent->exactType == vpiPackedArrayVar;
  if (handle->form != VPIObjectForm::Indexed ||
      handle->selectionSteps.empty() ||
      !handle->selectionSteps.back().arrayDimension ||
      !handle->selectionSteps.back().packed)
    return false;
  switch (objectType) {
  case vpiEnumNet:
  case vpiStructNet:
  case vpiPackedArrayNet:
  case vpiStructVar:
  case vpiUnionVar:
  case vpiEnumVar:
  case vpiPackedArrayVar:
    return true;
  default:
    return false;
  }
}

bool supportsIndexQuery(const __vpiHandle *handle, uint32_t objectType) {
  return objectType == vpiNetBit || objectType == vpiRegBit ||
         isIndexedArrayMember(handle) ||
         isIndexedPackedArrayMember(handle, objectType);
}

bool staticArrayMemberIndexSteps(__vpiHandle *handle,
                                 std::vector<VPISelectionStep> &steps) {
  if (!handle || handle->form != VPIObjectForm::Design)
    return false;
  TALOS_RT_TRY {
    steps.clear();
    talos_rt_design_cursor_v1 cursor = handle->cursor;
    bool foundMember = false;
    while (true) {
      VPIArrayMemberInfo member{};
      talos_rt_status status = talos_rt_cached_vpi_array_member(
          handle->owner->context, cursor, &member);
      if (status == TALOS_RT_EOF)
        return foundMember;
      if (status != TALOS_RT_OK || member.array.offset == cursor.offset)
        return false;
      foundMember = true;
      std::vector<VPISelectionStep> dimensions(member.index.dimensionCount);
      if (member.index.sparse) {
        int64_t index = 0;
        if (dimensions.size() != 1 ||
            talos_rt_cached_vpi_relation_index_ordinal_key(
                handle->owner->context, member.index, member.ordinal, &index) !=
                TALOS_RT_OK)
          return false;
        dimensions[0].index = index;
        dimensions[0].selectionOrdinal = 0;
        dimensions[0].arrayDimension = true;
      } else {
        uint64_t flattened = member.ordinal;
        for (size_t dimension = member.index.dimensionCount; dimension != 0;) {
          --dimension;
          int64_t left = 0, right = 0;
          if (talos_rt_cached_vpi_relation_index_dimension(
                  handle->owner->context, member.index,
                  static_cast<uint32_t>(dimension), &left,
                  &right) != TALOS_RT_OK)
            return false;
          uint64_t ordinal = 0, extent = 0;
          if (!sourceIndexOrdinal(left, right, left, ordinal, extent) ||
              extent == 0)
            return false;
          uint64_t coordinate = flattened % extent;
          flattened /= extent;
          dimensions[dimension].index =
              left >= right ? left - static_cast<int64_t>(coordinate)
                            : left + static_cast<int64_t>(coordinate);
          dimensions[dimension].selectionOrdinal =
              static_cast<uint32_t>(dimension);
          dimensions[dimension].arrayDimension = true;
        }
        if (flattened != 0)
          return false;
      }
      steps.insert(steps.begin(), dimensions.begin(), dimensions.end());
      cursor = member.array;
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not allocate VPI member indices", vpiSystem);
    return false;
  }
}

uint32_t
indexedResultType(__vpiHandle *source,
                  const talos::reflection::VPIIndexedAccessDescriptor &access,
                  talos_rt_design_cursor_v1 semanticType,
                  bool selectedPhysicalUnpackedArray, bool terminalBit) {
  if (terminalBit)
    return access.terminalResult;
  if (selectedPhysicalUnpackedArray)
    return access.unpackedFallback;
  if (access.mapSemanticType && semanticType.offset != 0) {
    uint32_t publicTypespec = semanticTypespecKind(source->owner, semanticType);
    if (const auto *mapping = talos::reflection::findVPIIndexedTypeResult(
            access.accessKind, publicTypespec))
      return mapping->resultType;
  }
  return access.packedFallback;
}

// Ordinary event arrays select immutable event declarations. Class properties
// instead store event references in the receiver (or static backing storage),
// so their selected handles retain the same typed member and a storage slice.
bool isStoredClassEventArray(__vpiHandle *source) {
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

bool indexedInfoForSteps(__vpiHandle *source,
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
                            std::vector<VPISelectionStep> steps) {
  if (!source || steps.empty())
    return nullptr;
  talos_rt_design_info_v1 info{};
  if (!indexedInfoForSteps(source, steps, info)) {
    setError(source->owner, "indexed VPI metadata lookup failed", vpiInternal);
    return nullptr;
  }
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = source->owner;
    handle->kind = VPIHandleKind::Object;
    handle->form = VPIObjectForm::Indexed;
    handle->cursor = source->cursor;
    handle->semanticCursor = steps.back().semanticType;
    handle->exactVpiType = steps.back().exactVpiType;
    handle->statement = source->statement;
    handle->protectedObject = source->protectedObject;
    handle->allocationScheme = source->allocationScheme;
    handle->classDefinitionOrigin = source->classDefinitionOrigin;
    handle->dynamicObject = source->dynamicObject;
    handle->dynamicIdentity = source->dynamicIdentity;
    handle->frameActivation = source->frameActivation;
    handle->localDeclarationID = source->localDeclarationID;
    handle->suppressSemanticDimension = steps.back().suppressSemanticDimension;
    handle->selectionRootType = rootType;
    handle->selectionAccessKind = accessKind;
    handle->selectionBitOffset = steps.back().bitOffset;
    handle->selectionSteps = std::move(steps);
    handle->hasInfo = true;
    handle->info = info;
    return keepHandle(source->owner, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate indexed VPI handle", vpiSystem);
    return nullptr;
  }
}

vpiHandle
makeInterfaceSelectionHandle(__vpiHandle *source, uint32_t rootType,
                             const std::vector<VPISelectionStep> &steps) {
  if (!source)
    return nullptr;
  TALOS_RT_TRY {
    return makeIndexedHandle(
        source, rootType,
        talos::reflection::VPIIndexedAccessKind::VariableElement, steps);
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate virtual-interface selection",
             vpiSystem);
    return nullptr;
  }
}

VPIInterModPathEndpoint interModPathEndpointFor(const __vpiHandle &port) {
  VPIInterModPathEndpoint endpoint;
  endpoint.form = port.form;
  endpoint.cursor = port.cursor;
  endpoint.exactVpiType =
      static_cast<uint32_t>(vpiTypeForHandle(const_cast<__vpiHandle *>(&port)));
  endpoint.selectionRootType = port.selectionRootType;
  endpoint.selectionAccessKind = port.selectionAccessKind;
  endpoint.selectionBitOffset = port.selectionBitOffset;
  endpoint.allocationScheme = port.allocationScheme;
  endpoint.selectionSteps = port.selectionSteps;
  return endpoint;
}

bool sameInterModPathEndpoint(const VPIInterModPathEndpoint &first,
                              const VPIInterModPathEndpoint &second) {
  if (first.form != second.form ||
      first.cursor.offset != second.cursor.offset ||
      first.exactVpiType != second.exactVpiType ||
      first.selectionRootType != second.selectionRootType ||
      first.selectionAccessKind != second.selectionAccessKind ||
      first.selectionBitOffset != second.selectionBitOffset ||
      first.selectionSteps.size() != second.selectionSteps.size())
    return false;
  return std::equal(
      first.selectionSteps.begin(), first.selectionSteps.end(),
      second.selectionSteps.begin(),
      [](const VPISelectionStep &a, const VPISelectionStep &b) {
        return a.physicalType.offset == b.physicalType.offset &&
               a.semanticType.offset == b.semanticType.offset &&
               a.bitOffset == b.bitOffset && a.bitWidth == b.bitWidth &&
               a.index == b.index && a.selectionOrdinal == b.selectionOrdinal &&
               a.exactVpiType == b.exactVpiType && a.packed == b.packed &&
               a.arrayDimension == b.arrayDimension &&
               a.memberSemanticParent.offset == b.memberSemanticParent.offset &&
               a.memberSelection == b.memberSelection &&
               a.aggregateBoundary == b.aggregateBoundary &&
               a.suppressSemanticDimension == b.suppressSemanticDimension &&
               a.managedContainer == b.managedContainer &&
               sameAssociativeSelection(a.associativeKey, b.associativeKey);
      });
}

vpiHandle
makeInterModPathEndpointHandle(VPIState *state,
                               const VPIInterModPathEndpoint &endpoint) {
  if (endpoint.form == VPIObjectForm::Design)
    return makeHandle(state, endpoint.cursor, endpoint.exactVpiType);
  if (endpoint.form != VPIObjectForm::Indexed ||
      endpoint.selectionSteps.empty())
    return nullptr;
  TALOS_RT_TRY {
    __vpiHandle source;
    source.owner = state;
    source.cursor = endpoint.cursor;
    source.form = endpoint.form;
    source.exactVpiType = endpoint.exactVpiType;
    source.selectionRootType = endpoint.selectionRootType;
    source.selectionAccessKind = endpoint.selectionAccessKind;
    source.selectionBitOffset = endpoint.selectionBitOffset;
    source.allocationScheme = endpoint.allocationScheme;
    return makeIndexedHandle(&source, endpoint.selectionRootType,
                             endpoint.selectionAccessKind,
                             endpoint.selectionSteps);
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not copy VPI intermodule-path endpoint", vpiSystem);
    return nullptr;
  }
}

vpiHandle makeRelationIndexedHandle(__vpiHandle *source, uint32_t rootType,
                                    std::vector<VPISelectionStep> steps,
                                    uint64_t remainingElements,
                                    int64_t nextLeft, int64_t nextRight);

vpiHandle makeIndexedPrefix(__vpiHandle *source, size_t count) {
  if (!source || source->form != VPIObjectForm::Indexed ||
      count > source->selectionSteps.size())
    return nullptr;
  if (count == 0) {
    vpiHandle result = makeRelatedHandle(
        source, source->cursor, source->selectionRootType, source->statement);
    if (result && source->localDeclarationID) {
      auto *handle = findHandle(result);
      if (!handle)
        return nullptr;
      handle->frameActivation = source->frameActivation;
      handle->localDeclarationID = source->localDeclarationID;
      handle->allocationScheme = source->allocationScheme;
    }
    return result;
  }
  TALOS_RT_TRY {
    std::vector<VPISelectionStep> prefix(
        source->selectionSteps.begin(), source->selectionSteps.begin() + count);
    if (source->selectionAccessKind ==
            talos::reflection::VPIIndexedAccessKind::RelationElement &&
        !isStoredClassEventArray(source)) {
      VPIRelationIndexInfo index{};
      if (talos_rt_cached_vpi_relation_index(
              source->owner->context, source->cursor, &index) != TALOS_RT_OK ||
          index.sparse || count >= index.dimensionCount)
        return nullptr;
      uint64_t remaining = 1;
      int64_t nextLeft = 0, nextRight = 0;
      for (uint32_t dimension = static_cast<uint32_t>(count);
           dimension != index.dimensionCount; ++dimension) {
        int64_t left = 0, right = 0;
        if (talos_rt_cached_vpi_relation_index_dimension(
                source->owner->context, index, dimension, &left, &right) !=
            TALOS_RT_OK)
          return nullptr;
        uint64_t ordinal = 0, extent = 0;
        if (!sourceIndexOrdinal(left, right, left, ordinal, extent) ||
            remaining > UINT32_MAX / extent)
          return nullptr;
        if (dimension == count) {
          nextLeft = left;
          nextRight = right;
        }
        remaining *= extent;
      }
      return makeRelationIndexedHandle(source, source->selectionRootType,
                                       std::move(prefix), remaining, nextLeft,
                                       nextRight);
    }
    return makeIndexedHandle(source, source->selectionRootType,
                             source->selectionAccessKind, std::move(prefix));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate indexed VPI prefix", vpiSystem);
    return nullptr;
  }
}

// Dynamic arrays, queues and associative arrays: their storage holds a
// managed container reference, not element values.
bool isManagedArrayKind(uint32_t kind) {
  return kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
         kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE ||
         kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY;
}

// Their elements live in that container, which VPI does not reach yet.
void noticeManagedElementsUnavailable(VPIState *state) {
  setError(state,
           "elements of a dynamic array, queue or associative array are not "
           "available through VPI",
           vpiNotice);
}

// Whether a fixed unpacked array has a dynamic, queue or associative dimension
// below its own, as int fa[2][] does. Physical layout stops at that
// dimension's managed reference, so only the semantic type shows it.
bool hasManagedArrayDimensionBelow(__vpiHandle *handle,
                                   talos_rt_design_cursor_v1 semantic) {
  talos_rt_design_semantic_type_info_v1 type{};
  if (!semanticTypeInfo(handle, semantic, type))
    return false;
  while (type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
    talos_rt_design_cursor_v1 child{};
    if (!semanticElement(handle, semantic, child) ||
        !semanticTypeInfo(handle, child, type))
      return false;
    if (isManagedArrayKind(type.kind))
      return true;
    semantic = child;
  }
  return false;
}

bool isVirtualInterfaceSequence(__vpiHandle *source,
                                talos_rt_design_cursor_v1 semantic) {
  for (;;) {
    talos_rt_design_semantic_type_info_v1 info{};
    if (!semanticTypeInfo(source, semantic, info))
      return false;
    if (info.kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE)
      return true;
    if (info.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY &&
        info.kind != TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY &&
        info.kind != TALOS_RT_DESIGN_SEMANTIC_QUEUE &&
        info.kind != TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY)
      return false;
    if (!semanticElement(source, semantic, semantic))
      return false;
  }
}

bool readManagedSelectionWord(__vpiHandle *source,
                              const std::vector<VPISelectionStep> &steps,
                              uint64_t &word);

bool sequentialContainerElement(__vpiHandle *source,
                                talos_rt_design_cursor_v1 semantic,
                                uint64_t word, std::optional<uint64_t> index,
                                VPIContainerElementSnapshot &snapshot) {
  snapshot = {};
  talos_rt_design_semantic_type_info_v1 parent{};
  talos_rt_design_cursor_v1 childSemantic{};
  if (!semanticTypeInfo(source, semantic, parent) ||
      !semanticElement(source, semantic, childSemantic))
    return false;
  if (parent.kind != TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY &&
      parent.kind != TALOS_RT_DESIGN_SEMANTIC_QUEUE)
    return false;
  if (!word)
    return !index;
  auto *object =
      reinterpret_cast<talos_rt_object_v1 *>(static_cast<uintptr_t>(word));
  if (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(object)) != word ||
      !talos_rt_managed_object_belongs_to(source->owner->context, object)) {
    setError(source->owner, "invalid array container reference", vpiNotice);
    return false;
  }
  const auto status =
      talos_rt_container_element_snapshot(object, index, &snapshot);
  if (status != TALOS_RT_OK) {
    if (status != TALOS_RT_EOF)
      setError(source->owner, "could not inspect array container",
               status == TALOS_RT_OUT_OF_MEMORY ||
                       status == TALOS_RT_OUT_OF_RESOURCES
                   ? vpiSystem
                   : vpiNotice);
    return false;
  }
  const uint32_t expectedContainer =
      parent.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY
          ? TALOS_RT_CONTAINER_DYNAMIC_ARRAY
          : TALOS_RT_CONTAINER_QUEUE;
  VPIValueLayoutOwner layout;
  auto match = talos_rt_cached_vpi_value_layout_owner(source->owner->context,
                                                      source->cursor, &layout);
  if (match == TALOS_RT_OK)
    match = talos_rt_vpi_element_matches(source->owner->context, layout,
                                         childSemantic, snapshot.element);
  if (snapshot.kind != expectedContainer || match != TALOS_RT_OK) {
    setError(
        source->owner, "array container does not match its declared layout",
        match == TALOS_RT_OUT_OF_MEMORY || match == TALOS_RT_OUT_OF_RESOURCES
            ? vpiSystem
            : vpiNotice);
    return false;
  }
  return true;
}

bool snapshotIndexEquals(const VPISnapshotValue &key, PLI_INT32 index);
bool messageElementDescriptor(__vpiHandle *source,
                              std::optional<VPIValueLayoutOwner> layoutOwner,
                              talos_rt_design_cursor_v1 semantic,
                              talos_rt_element_type_v1 &element);
std::shared_ptr<const VPISnapshotValue>
snapshotMessageValue(__vpiHandle *source, talos_rt_gc_lane_v1 *lane,
                     std::optional<VPIValueLayoutOwner> layoutOwner,
                     talos_rt_design_cursor_v1 semantic,
                     const talos_rt_element_type_v1 &element,
                     const uint8_t *bytes);

bool interfaceAssociativeSnapshot(__vpiHandle *source,
                                  talos_rt_design_cursor_v1 semantic,
                                  uint64_t word, VPIAssocSnapshot &snapshot,
                                  VPIValueLayoutOwner &layout,
                                  talos_rt_design_cursor_v1 &keySemantic,
                                  talos_rt_element_type_v1 &keyElement) {
  snapshot = {};
  talos_rt_design_semantic_type_edge_v1 keyEdge{};
  talos_rt_design_semantic_type_info_v1 keyInfo{};
  talos_rt_design_cursor_v1 element{};
  if (!semanticEdge(source, semantic, 0, keyEdge) ||
      keyEdge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_ASSOC_INDEX ||
      !semanticTypeInfo(source, keyEdge.child, keyInfo) ||
      !semanticElement(source, semantic, element) ||
      talos_rt_cached_vpi_value_layout_owner(
          source->owner->context, source->cursor, &layout) != TALOS_RT_OK) {
    setError(source->owner,
             "associative virtual-interface layout is unavailable", vpiNotice);
    return false;
  }
  keySemantic = keyEdge.child;
  if (!word)
    return true;
  auto *object = talos_rt_object_from_managed_word(word);
  if (word != talos_rt_managed_word_from_object(object) ||
      !talos_rt_managed_object_belongs_to(source->owner->context, object)) {
    setError(source->owner, "invalid associative virtual-interface reference",
             vpiNotice);
    return false;
  }
  auto status = talos_rt_assoc_snapshot(object, &snapshot);
  if (status == TALOS_RT_OK)
    status = talos_rt_vpi_element_matches(source->owner->context, layout,
                                          element, snapshot.element);
  if (status != TALOS_RT_OK) {
    setError(source->owner, "associative virtual-interface storage mismatch",
             status == TALOS_RT_OUT_OF_MEMORY ||
                     status == TALOS_RT_OUT_OF_RESOURCES
                 ? vpiSystem
                 : vpiNotice);
    return false;
  }
  if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD) {
    if (keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_UNTYPED)
      return true;
  } else if (messageElementDescriptor(source, layout, keySemantic,
                                      keyElement)) {
    switch (snapshot.keyKind) {
    case TALOS_RT_ASSOC_KEY_SIGNED:
    case TALOS_RT_ASSOC_KEY_UNSIGNED:
      if ((keyElement.kind == TALOS_RT_ELEMENT_BITS ||
           keyElement.kind == TALOS_RT_ELEMENT_LOGIC) &&
          keyElement.bit_width == snapshot.keyWidth &&
          ((keyInfo.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0) ==
              (snapshot.keyKind == TALOS_RT_ASSOC_KEY_SIGNED))
        return true;
      break;
    case TALOS_RT_ASSOC_KEY_STRING:
      if (keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_STRING)
        return true;
      break;
    case TALOS_RT_ASSOC_KEY_CLASS:
      if (keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS)
        return true;
      break;
    case TALOS_RT_ASSOC_KEY_PROCESS:
      if (keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS)
        return true;
      break;
    case TALOS_RT_ASSOC_KEY_ELEMENT:
      if (snapshot.keyElement) {
        const auto match = talos_rt_vpi_element_matches(
            source->owner->context, layout, keySemantic, snapshot.keyElement);
        if (match == TALOS_RT_OK)
          return true;
        if (match == TALOS_RT_OUT_OF_MEMORY ||
            match == TALOS_RT_OUT_OF_RESOURCES) {
          setError(source->owner, "could not validate associative index layout",
                   vpiSystem);
          return false;
        }
      }
      break;
    }
  }
  if (!source->owner->errorLevel)
    setError(source->owner,
             "associative index does not match its declared type", vpiNotice);
  return false;
}

bool interfaceAssociativeKeys(
    __vpiHandle *source, const std::vector<VPISelectionStep> &steps,
    talos_rt_design_cursor_v1 semantic,
    std::vector<std::shared_ptr<const VPIAssociativeSelection>> &keys) {
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
    return false;
  TALOS_RT_TRY {
    uint64_t word = 0;
    VPIAssocSnapshot snapshot;
    VPIValueLayoutOwner layout;
    talos_rt_design_cursor_v1 keySemantic{};
    talos_rt_element_type_v1 keyElement{};
    if (!readManagedSelectionWord(source, steps, word) ||
        !interfaceAssociativeSnapshot(source, semantic, word, snapshot, layout,
                                      keySemantic, keyElement))
      return false;
    for (auto &entry : snapshot.entries) {
      auto key = std::make_shared<VPIAssociativeSelection>();
      key->kind = snapshot.keyKind;
      key->width = entry.keyWidth;
      key->identity = std::move(entry.identity);
      if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD) {
        if (!entry.keyWidth || entry.keyWidth > SIZE_MAX - 63 ||
            entry.key.size() != (entry.keyWidth + 7) / 8)
          return false;
        auto expression = std::make_shared<VPISnapshotValue>();
        expression->integral = expression->unsignedIndex = true;
        expression->indexExpression = true;
        expression->constType = vpiBinaryConst;
        expression->bitWidth = entry.keyWidth;
        expression->value.assign((entry.keyWidth + 63) / 64, 0);
        expression->unknown.assign(expression->value.size(), 0);
        for (size_t byte = 0; byte != entry.key.size(); ++byte)
          expression->value[byte / 8] |= uint64_t{entry.key[byte]}
                                         << ((byte % 8) * 8);
        key->expression = std::move(expression);
      } else {
        const uint64_t planes =
            (keyElement.flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1;
        const bool integral = snapshot.keyKind == TALOS_RT_ASSOC_KEY_SIGNED ||
                              snapshot.keyKind == TALOS_RT_ASSOC_KEY_UNSIGNED;
        if (!keyElement.value_size ||
            keyElement.value_size > SIZE_MAX / planes ||
            entry.key.size() != keyElement.value_size * (integral ? 1 : planes))
          return false;
        entry.key.resize(keyElement.value_size * planes, 0);
        key->expression =
            snapshotMessageValue(source, managed.getLane(), layout, keySemantic,
                                 keyElement, entry.key.data());
        if (!key->expression)
          return false;
      }
      keys.push_back(std::move(key));
    }
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner,
             "could not copy associative virtual-interface indices", vpiSystem);
    return false;
  }
}

bool readInterfaceAssociativeElement(
    __vpiHandle *source, talos_rt_design_cursor_v1 semantic, uint64_t word,
    const VPIAssociativeSelection &key, std::vector<uint8_t> &value,
    const talos_rt_element_type_v1 **element = nullptr) {
  VPIAssocSnapshot snapshot;
  VPIValueLayoutOwner layout;
  talos_rt_design_cursor_v1 keySemantic{};
  talos_rt_element_type_v1 keyElement{};
  if (!interfaceAssociativeSnapshot(source, semantic, word, snapshot, layout,
                                    keySemantic, keyElement))
    return false;
  if (snapshot.keyKind != key.kind)
    return false;
  for (auto &entry : snapshot.entries)
    if (entry.keyWidth == key.width && entry.identity == key.identity) {
      value = std::move(entry.value);
      if (element)
        *element = snapshot.element;
      return true;
    }
  return false;
}

bool appendInterfaceAssociativeSelection(
    __vpiHandle *source, talos_rt_design_cursor_v1 semantic,
    std::shared_ptr<const VPIAssociativeSelection> key,
    std::vector<VPISelectionStep> &steps) {
  talos_rt_design_cursor_v1 childSemantic{}, childPhysical{};
  if (!semanticElement(source, semantic, childSemantic) ||
      talos_rt_cached_vpi_value_element_type(source->owner->context,
                                             source->cursor, childSemantic,
                                             &childPhysical) != TALOS_RT_OK)
    return false;
  talos_rt_design_type_info_v1 childType{};
  uint32_t currentType = steps.empty()
                             ? static_cast<uint32_t>(vpiTypeForHandle(source))
                             : steps.back().exactVpiType;
  const auto *access = talos::reflection::findVPIIndexedAccess(currentType);
  if (!access ||
      access->accessKind !=
          talos::reflection::VPIIndexedAccessKind::VariableElement ||
      talos_rt_cached_design_type_info(source->owner->context, childPhysical,
                                       &childType) != TALOS_RT_OK ||
      steps.size() > UINT32_MAX)
    return false;
  VPISelectionStep step;
  step.physicalType = childPhysical;
  step.semanticType = childSemantic;
  step.bitWidth = childType.bit_width;
  step.selectionOrdinal = static_cast<uint32_t>(steps.size());
  step.exactVpiType =
      indexedResultType(source, *access, childSemantic,
                        childType.kind == TALOS_RT_DESIGN_TYPE_ARRAY &&
                            !(childType.flags & TALOS_RT_DESIGN_TYPE_PACKED),
                        false);
  if (!step.exactVpiType)
    return false;
  step.arrayDimension = step.managedContainer = true;
  step.associativeKey = std::move(key);
  steps.push_back(std::move(step));
  return true;
}

bool appendIndexedSelection(__vpiHandle *source,
                            talos::reflection::VPIIndexedAccessKind accessKind,
                            int64_t index,
                            std::vector<VPISelectionStep> &steps) {
  talos_rt_design_info_v1 object{};
  if (talos_rt_cached_design_info(source->owner->context, source->cursor,
                                  &object) != TALOS_RT_OK ||
      object.type_offset == 0) {
    setError(source->owner, "indexed VPI object has no physical type",
             vpiNotice);
    return false;
  }
  talos_rt_design_cursor_v1 physical{
      steps.empty() ? object.type_offset : steps.back().physicalType.offset};
  talos_rt_design_cursor_v1 semantic{};
  if (!steps.empty())
    semantic = steps.back().semanticType;
  else
    (void)talos_rt_cached_design_semantic_root(source->owner->context,
                                               source->cursor, &semantic);
  if (!steps.empty() && steps.back().suppressSemanticDimension)
    return false;

  uint32_t currentType = steps.empty()
                             ? static_cast<uint32_t>(vpiTypeForHandle(source))
                             : steps.back().exactVpiType;
  const auto *access = talos::reflection::findVPIIndexedAccess(currentType);
  if (!access || access->accessKind != accessKind)
    return false;

  talos_rt_design_type_info_v1 type{};
  if (talos_rt_cached_design_type_info(source->owner->context, physical,
                                       &type) != TALOS_RT_OK) {
    setError(source->owner, "indexed VPI type metadata lookup failed",
             vpiInternal);
    return false;
  }
  talos_rt_design_semantic_type_info_v1 semanticInfo{};
  if (semantic.offset && semanticTypeInfo(source, semantic, semanticInfo) &&
      semanticInfo.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY &&
      isVirtualInterfaceSequence(source, semantic)) {
    if (index < INT32_MIN || index > INT32_MAX ||
        type.kind != TALOS_RT_DESIGN_TYPE_SCALAR || type.bit_width != 64 ||
        type.flags != 0)
      return false;
    std::vector<std::shared_ptr<const VPIAssociativeSelection>> keys;
    if (!interfaceAssociativeKeys(source, steps, semantic, keys))
      return false;
    for (auto &key : keys)
      if (snapshotIndexEquals(*key->expression, static_cast<PLI_INT32>(index)))
        return appendInterfaceAssociativeSelection(source, semantic,
                                                   std::move(key), steps);
    return false;
  }
  if (semantic.offset && semanticTypeInfo(source, semantic, semanticInfo) &&
      (semanticInfo.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
       semanticInfo.kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE) &&
      isVirtualInterfaceSequence(source, semantic)) {
    if (index < 0 || type.kind != TALOS_RT_DESIGN_TYPE_SCALAR ||
        type.bit_width != 64 || type.flags != 0)
      return false;
    talos_rt_design_cursor_v1 childSemantic{}, childPhysical{};
    if (!semanticElement(source, semantic, childSemantic) ||
        talos_rt_cached_vpi_value_element_type(source->owner->context,
                                               source->cursor, childSemantic,
                                               &childPhysical) != TALOS_RT_OK) {
      setError(source->owner, "virtual-interface array layout is unavailable",
               vpiNotice);
      return false;
    }
    talos_rt_design_type_info_v1 childType{};
    if (talos_rt_cached_design_type_info(source->owner->context, childPhysical,
                                         &childType) != TALOS_RT_OK)
      return false;
    ManagedExecutionScope managed(source->owner->context);
    if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
      return false;
    uint64_t word = 0;
    VPIContainerElementSnapshot selected;
    if (!readManagedSelectionWord(source, steps, word) ||
        !sequentialContainerElement(source, semantic, word,
                                    static_cast<uint64_t>(index), selected))
      return false;
    const uint32_t resultType =
        indexedResultType(source, *access, childSemantic,
                          childType.kind == TALOS_RT_DESIGN_TYPE_ARRAY &&
                              !(childType.flags & TALOS_RT_DESIGN_TYPE_PACKED),
                          false);
    if (!resultType || steps.size() > UINT32_MAX)
      return false;
    VPISelectionStep step;
    step.physicalType = childPhysical;
    step.semanticType = childSemantic;
    step.bitWidth = childType.bit_width;
    step.index = index;
    step.selectionOrdinal = static_cast<uint32_t>(steps.size());
    step.exactVpiType = resultType;
    step.arrayDimension = step.managedContainer = true;
    steps.push_back(step);
    return true;
  }
  // Other dynamic arrays, queues and associative arrays keep their elements
  // in the managed container their storage references.
  if (semantic.offset && semanticTypeInfo(source, semantic, semanticInfo) &&
      isManagedArrayKind(semanticInfo.kind)) {
    noticeManagedElementsUnavailable(source->owner);
    return false;
  }
  const bool isArray = type.kind == TALOS_RT_DESIGN_TYPE_ARRAY;
  const bool packed = (type.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0;
  if ((!isArray && (!packed || type.bit_width <= 1)) ||
      (isArray && type.element_type.offset == 0))
    return false;
  if (!isArray && !supportsPackedBitSelect(source, semantic, currentType))
    return false;

  uint64_t ordinal = 0, extent = 0;
  if (!sourceIndexOrdinal(type.range_left, type.range_right, index, ordinal,
                          extent))
    return false;

  talos_rt_design_cursor_v1 selectedPhysical = physical;
  talos_rt_design_type_info_v1 selectedType = type;
  uint64_t selectedWidth = 1;
  if (isArray) {
    selectedPhysical = type.element_type;
    if (talos_rt_cached_design_type_info(source->owner->context,
                                         selectedPhysical,
                                         &selectedType) != TALOS_RT_OK) {
      setError(source->owner, "indexed VPI element type lookup failed",
               vpiInternal);
      return false;
    }
    selectedWidth = selectedType.bit_width;
  }
  uint64_t storageOrdinal = packed ? extent - 1 - ordinal : ordinal;
  uint64_t stride = isArray ? type.bit_width / extent : selectedWidth;
  if (selectedWidth == 0 ||
      storageOrdinal > (std::numeric_limits<uint64_t>::max() / stride)) {
    setError(source->owner, "indexed VPI bit offset overflow", vpiInternal);
    return false;
  }
  uint64_t delta = storageOrdinal * stride;
  uint64_t previousOffset = steps.empty() ? 0 : steps.back().bitOffset;
  if (delta > std::numeric_limits<uint64_t>::max() - previousOffset) {
    setError(source->owner, "indexed VPI cumulative offset overflow",
             vpiInternal);
    return false;
  }

  talos_rt_design_cursor_v1 selectedSemantic = semantic;
  if (isArray && semantic.offset != 0) {
    talos_rt_design_cursor_v1 element{};
    if (!semanticElement(source, semantic, element))
      return false;
    selectedSemantic = element;
  }
  bool terminalBit = !isArray;
  if (isArray && packed && selectedWidth == 1 &&
      selectedType.kind == TALOS_RT_DESIGN_TYPE_SCALAR) {
    uint32_t publicTypespec =
        selectedSemantic.offset == 0
            ? 0
            : semanticTypespecKind(source->owner, selectedSemantic);
    terminalBit = publicTypespec == 0 || publicTypespec == vpiBitTypespec ||
                  publicTypespec == vpiLogicTypespec;
  }
  bool selectedPhysicalUnpackedArray =
      selectedType.kind == TALOS_RT_DESIGN_TYPE_ARRAY &&
      (selectedType.flags & TALOS_RT_DESIGN_TYPE_PACKED) == 0;
  uint32_t resultType =
      indexedResultType(source, *access, selectedSemantic,
                        selectedPhysicalUnpackedArray, terminalBit);
  if (resultType == 0)
    return false;
  bool aggregateBoundary =
      !isArray && (type.kind == TALOS_RT_DESIGN_TYPE_STRUCT ||
                   type.kind == TALOS_RT_DESIGN_TYPE_UNION);
  if (steps.size() > UINT32_MAX) {
    setError(source->owner, "indexed VPI selection depth exceeds ABI",
             vpiInternal);
    return false;
  }
  steps.push_back({selectedPhysical,
                   selectedSemantic,
                   previousOffset + delta,
                   selectedWidth,
                   index,
                   static_cast<uint32_t>(steps.size()),
                   resultType,
                   {},
                   packed,
                   isArray,
                   false,
                   aggregateBoundary,
                   terminalBit});
  return true;
}

bool appendAggregateMemberSelection(
    __vpiHandle *source, talos::reflection::VPIIndexedAccessKind accessKind,
    uint32_t edgeIndex, std::vector<VPISelectionStep> &steps) {
  talos_rt_design_info_v1 object{};
  if (talos_rt_cached_design_info(source->owner->context, source->cursor,
                                  &object) != TALOS_RT_OK ||
      object.type_offset == 0)
    return false;
  talos_rt_design_cursor_v1 physical{
      steps.empty() ? object.type_offset : steps.back().physicalType.offset};
  talos_rt_design_cursor_v1 semantic{};
  if (!steps.empty())
    semantic = steps.back().semanticType;
  else if (talos_rt_cached_design_semantic_root(source->owner->context,
                                                source->cursor,
                                                &semantic) != TALOS_RT_OK)
    return false;

  uint32_t currentType = steps.empty()
                             ? static_cast<uint32_t>(vpiTypeForHandle(source))
                             : steps.back().exactVpiType;
  const auto *access = talos::reflection::findVPIIndexedAccess(currentType);
  if (!access || access->accessKind != accessKind)
    return false;

  talos_rt_design_type_info_v1 aggregate{};
  talos_rt_design_semantic_type_info_v1 semanticInfo{};
  if (talos_rt_cached_design_type_info(source->owner->context, physical,
                                       &aggregate) != TALOS_RT_OK ||
      (aggregate.kind != TALOS_RT_DESIGN_TYPE_STRUCT &&
       aggregate.kind != TALOS_RT_DESIGN_TYPE_UNION) ||
      !semanticTypeInfo(source, semantic, semanticInfo) ||
      (semanticInfo.kind != TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT &&
       semanticInfo.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT &&
       semanticInfo.kind != TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION &&
       semanticInfo.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION))
    return false;

  talos_rt_design_semantic_type_edge_v1 edge{};
  if (!semanticEdge(source, semantic, edgeIndex, edge) ||
      edge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER)
    return false;
  talos_rt_design_cursor_v1 field{};
  talos_rt_design_type_info_v1 fieldInfo{};
  talos_rt_design_type_info_v1 selectedType{};
  if (talos_rt_cached_design_type_child(source->owner->context, physical,
                                        edge.ordinal, &field) != TALOS_RT_OK ||
      talos_rt_cached_design_type_info(source->owner->context, field,
                                       &fieldInfo) != TALOS_RT_OK ||
      fieldInfo.kind != TALOS_RT_DESIGN_TYPE_FIELD ||
      fieldInfo.element_type.offset == 0 ||
      talos_rt_cached_design_type_info(source->owner->context,
                                       fieldInfo.element_type,
                                       &selectedType) != TALOS_RT_OK)
    return false;

  const bool unpackedArray =
      selectedType.kind == TALOS_RT_DESIGN_TYPE_ARRAY &&
      (selectedType.flags & TALOS_RT_DESIGN_TYPE_PACKED) == 0;
  uint32_t resultType =
      indexedResultType(source, *access, edge.child, unpackedArray, false);
  if (resultType == 0 || steps.size() > UINT32_MAX)
    return false;
  uint64_t previousOffset = steps.empty() ? 0 : steps.back().bitOffset;
  if (fieldInfo.packed_offset > UINT64_MAX - previousOffset)
    return false;
  steps.push_back({fieldInfo.element_type, edge.child,
                   previousOffset + fieldInfo.packed_offset,
                   fieldInfo.bit_width, static_cast<int64_t>(edge.ordinal),
                   edgeIndex, resultType, semantic,
                   (aggregate.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0, false,
                   true, false, false});
  return true;
}

vpiHandle handleByAggregateMember(__vpiHandle *source, uint32_t edgeIndex) {
  if (!source || (source->form != VPIObjectForm::Design &&
                  source->form != VPIObjectForm::Indexed))
    return nullptr;
  const uint32_t sourceType = static_cast<uint32_t>(vpiTypeForHandle(source));
  const auto *access = talos::reflection::findVPIIndexedAccess(sourceType);
  if (!access || access->accessKind ==
                     talos::reflection::VPIIndexedAccessKind::RelationElement)
    return nullptr;
  TALOS_RT_TRY {
    std::vector<VPISelectionStep> steps;
    uint32_t rootType = sourceType;
    auto accessKind = access->accessKind;
    if (source->form == VPIObjectForm::Indexed) {
      rootType = source->selectionRootType;
      accessKind = source->selectionAccessKind;
      steps = source->selectionSteps;
    }
    if (!appendAggregateMemberSelection(source, accessKind, edgeIndex, steps))
      return nullptr;
    const auto *rootAccess = talos::reflection::findVPIIndexedAccess(rootType);
    if (!rootAccess || rootAccess->accessKind != accessKind ||
        !talos::reflection::indexedVPIResultAllowed(*rootAccess,
                                                    steps.back().exactVpiType))
      return nullptr;
    return makeIndexedHandle(source, rootType, accessKind, std::move(steps));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate aggregate-member VPI handle",
             vpiSystem);
    return nullptr;
  }
}

vpiHandle makeRelationIndexedHandle(__vpiHandle *source, uint32_t rootType,
                                    std::vector<VPISelectionStep> steps,
                                    uint64_t remainingElements,
                                    int64_t nextLeft, int64_t nextRight) {
  if (!source || steps.empty())
    return nullptr;
  talos_rt_design_info_v1 info{};
  if (talos_rt_cached_design_info(source->owner->context, source->cursor,
                                  &info) != TALOS_RT_OK) {
    setError(source->owner, "relation-indexed VPI metadata lookup failed",
             vpiInternal);
    return nullptr;
  }
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = source->owner;
    handle->kind = VPIHandleKind::Object;
    handle->form = VPIObjectForm::Indexed;
    handle->cursor = source->cursor;
    handle->semanticCursor = steps.back().semanticType;
    handle->exactVpiType = rootType;
    handle->statement = false;
    handle->protectedObject = source->protectedObject;
    handle->allocationScheme = source->allocationScheme;
    handle->classDefinitionOrigin = source->classDefinitionOrigin;
    handle->dynamicObject = source->dynamicObject;
    handle->dynamicIdentity = source->dynamicIdentity;
    handle->frameActivation = source->frameActivation;
    handle->localDeclarationID = source->localDeclarationID;
    handle->selectionRootType = rootType;
    handle->selectionAccessKind =
        talos::reflection::VPIIndexedAccessKind::RelationElement;
    handle->selectionBitOffset = steps.back().bitOffset;
    handle->selectionSteps = std::move(steps);
    handle->hasInfo = true;
    handle->info = info;
    handle->info.type_offset = 0;
    handle->info.bit_width = remainingElements;
    handle->info.range_left = nextLeft;
    handle->info.range_right = nextRight;
    return keepHandle(source->owner, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate relation-indexed VPI handle",
             vpiSystem);
    return nullptr;
  }
}

vpiHandle handleRelationByIndices(
    __vpiHandle *source,
    const talos::reflection::VPIIndexedAccessDescriptor &access,
    PLI_INT32 count, const PLI_INT32 *indices) {
  VPIRelationIndexInfo indexInfo{};
  if (talos_rt_cached_vpi_relation_index(source->owner->context, source->cursor,
                                         &indexInfo) != TALOS_RT_OK)
    return nullptr;
  size_t priorCount = source->form == VPIObjectForm::Indexed
                          ? source->selectionSteps.size()
                          : 0;
  if (priorCount > indexInfo.dimensionCount ||
      static_cast<uint64_t>(count) > indexInfo.dimensionCount - priorCount)
    return nullptr;

  TALOS_RT_TRY {
    std::vector<int64_t> requested;
    requested.reserve(priorCount + static_cast<size_t>(count));
    if (source->form == VPIObjectForm::Indexed)
      for (const VPISelectionStep &step : source->selectionSteps)
        requested.push_back(step.index);
    for (PLI_INT32 position = 0; position != count; ++position)
      requested.push_back(indices[position]);

    std::vector<VPISelectionStep> steps;
    steps.reserve(requested.size());
    uint64_t flattened = 0;
    talos_rt_design_cursor_v1 semantic{};
    (void)talos_rt_cached_design_semantic_root(source->owner->context,
                                               source->cursor, &semantic);
    for (size_t dimension = 0; dimension != requested.size(); ++dimension) {
      uint64_t ordinal = 0;
      uint64_t extent = 0;
      if (indexInfo.sparse) {
        uint32_t sparseOrdinal = 0;
        if (dimension != 0 ||
            talos_rt_cached_vpi_relation_index_key(
                source->owner->context, indexInfo, requested[dimension],
                &sparseOrdinal) != TALOS_RT_OK)
          return nullptr;
        ordinal = sparseOrdinal;
        extent = indexInfo.elementCount;
      } else {
        int64_t left = 0, right = 0;
        if (talos_rt_cached_vpi_relation_index_dimension(
                source->owner->context, indexInfo,
                static_cast<uint32_t>(dimension), &left,
                &right) != TALOS_RT_OK ||
            !sourceIndexOrdinal(left, right, requested[dimension], ordinal,
                                extent))
          return nullptr;
      }
      if (extent == 0 || ordinal > UINT32_MAX ||
          flattened > (UINT32_MAX - ordinal) / extent)
        return nullptr;
      flattened = flattened * extent + ordinal;
      bool packed = false;
      if (semantic.offset != 0) {
        talos_rt_design_semantic_type_info_v1 semanticInfo{};
        if (!semanticTypeInfo(source, semantic, semanticInfo))
          return nullptr;
        packed = semanticInfo.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY;
        talos_rt_design_cursor_v1 element{};
        if (!semanticElement(source, semantic, element))
          return nullptr;
        semantic = element;
      }
      steps.push_back({{},
                       semantic,
                       flattened,
                       0,
                       requested[dimension],
                       static_cast<uint32_t>(dimension),
                       access.unpackedFallback,
                       {},
                       packed,
                       true,
                       false,
                       false,
                       false});
    }

    if (requested.size() == indexInfo.dimensionCount) {
      VPIRelationRange range{};
      if (talos_rt_cached_vpi_relation_range(
              source->owner->context, source->cursor, access.relationSelector,
              true, &range) != TALOS_RT_OK ||
          range.count != indexInfo.elementCount || flattened >= range.count)
        return nullptr;
      talos_rt_design_cursor_v1 target{};
      uint32_t targetType = 0;
      bool targetIsStatement = false;
      if (talos_rt_cached_vpi_relation_target(
              source->owner->context, range.first + flattened, &target,
              &targetType, &targetIsStatement) != TALOS_RT_OK ||
          targetIsStatement ||
          !talos::reflection::indexedVPIResultAllowed(access, targetType))
        return nullptr;
      return makeHandle(source->owner, target, targetType, false,
                        talos::runtime::hasClassDefinitionValueOrigin(
                            static_cast<uint32_t>(vpiTypeForHandle(source)),
                            source->classDefinitionOrigin, targetType),
                        source->protectedObject);
    }

    uint64_t remaining = 1;
    int64_t nextLeft = 0, nextRight = 0;
    for (uint32_t dimension = static_cast<uint32_t>(requested.size());
         dimension != indexInfo.dimensionCount; ++dimension) {
      int64_t left = 0, right = 0;
      if (indexInfo.sparse || talos_rt_cached_vpi_relation_index_dimension(
                                  source->owner->context, indexInfo, dimension,
                                  &left, &right) != TALOS_RT_OK)
        return nullptr;
      uint64_t ordinal = 0, extent = 0;
      if (!sourceIndexOrdinal(left, right, left, ordinal, extent) ||
          remaining > UINT32_MAX / extent)
        return nullptr;
      if (dimension == requested.size()) {
        nextLeft = left;
        nextRight = right;
      }
      remaining *= extent;
    }
    return makeRelationIndexedHandle(source, access.sourceType,
                                     std::move(steps), remaining, nextLeft,
                                     nextRight);
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not perform relation-indexed VPI access",
             vpiSystem);
    return nullptr;
  }
}

vpiHandle makeSnapshotHandle(VPIState *state, talos_rt_design_cursor_v1 source,
                             std::shared_ptr<const VPISnapshotValue> value);

// A selected bit owns only itself and an alias of its copied parent arena.
// Wider values never allocate one node per bit merely to support indexing.
std::shared_ptr<const VPISnapshotValue>
snapshotBitSelection(__vpiHandle *source,
                     std::shared_ptr<const VPISnapshotValue> parent,
                     int64_t index) {
  if (!parent->variableView || !parent->integral || parent->array ||
      parent->bitWidth == 0 ||
      !talos::reflection::findVPIIndexedAccess(parent->exactType))
    return {};
  talos_rt_design_semantic_type_info_v1 semantic{};
  if (!semanticTypeInfo(source, parent->semantic, semantic))
    return {};
  int64_t left = parent->bitWidth - 1, right = 0;
  if (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) {
    left = semantic.range_left;
    right = semantic.range_right;
  }
  uint64_t ordinal = 0, extent = 0;
  if (!sourceIndexOrdinal(left, right, index, ordinal, extent) ||
      extent != parent->bitWidth)
    return {};
  TALOS_RT_TRY {
    using Owner =
        std::pair<std::shared_ptr<const VPISnapshotValue>, VPISnapshotValue>;
    auto owner = std::make_shared<Owner>();
    owner->first = std::move(parent);
    const auto &original = *owner->first;
    auto &bit = owner->second;
    bit.semantic = original.semantic;
    bit.parent = &original;
    bit.exactType = talos::reflection::findVPIIndexedAccess(original.exactType)
                        ->terminalResult;
    bit.bitWidth = 1;
    bit.variableView = bit.integral = bit.bitSelection = true;
    bit.readable = original.readable;
    bit.parentOrdinal = ordinal;
    bit.bitIndex = index;
    const uint64_t offset = extent - ordinal - 1;
    bit.value.assign(1, bit.readable
                            ? (original.value[offset / 64] >> (offset % 64)) & 1
                            : 0);
    bit.unknown.assign(
        1, bit.readable ? (original.unknown[offset / 64] >> (offset % 64)) & 1
                        : 0);
    return std::shared_ptr<const VPISnapshotValue>(owner, &bit);
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate copied bit selection",
             vpiSystem);
    return {};
  }
}

bool snapshotIndexEquals(const VPISnapshotValue &key, PLI_INT32 index) {
  if (!key.integral || !key.readable || !key.bitWidth)
    return false;
  // PLI_INT32 denotes a signed integer expression. Ordinary typed indices use
  // assignment conversion to the declared packed key width; wildcard indices
  // are unsigned and retain the input expression's 32-bit representation.
  if (key.unsignedIndex && key.bitWidth > 32)
    return false;
  for (uint64_t bit = 0; bit != key.bitWidth; ++bit) {
    const bool expected =
        bit < 32 ? (static_cast<uint32_t>(index) >> bit) & 1 : index < 0;
    if ((key.unknown[bit / 64] >> (bit % 64)) & 1 ||
        (((key.value[bit / 64] >> (bit % 64)) & 1) != expected))
      return false;
  }
  if (key.unsignedIndex && key.bitWidth < 32 &&
      (static_cast<uint32_t>(index) >> key.bitWidth) != 0)
    return false;
  return true;
}

vpiHandle handleByIndices(vpiHandle opaque, PLI_INT32 count,
                          const PLI_INT32 *indices,
                          bool directNameLookup = false) {
  __vpiHandle *source = validate(opaque, VPIHandleKind::Object);
  if (!source)
    return nullptr;
  // A direct hierarchical name may identify a protected object; the returned
  // handle retains that protection and gates subsequent access.  In contrast,
  // vpi_handle_by_index is an operation on an existing protected handle and is
  // denied by IEEE 1800's protected-object rules.
  if (!directNameLookup && !allowProtectedSource(source, "indexed access"))
    return nullptr;
  if (rejectUnavailableVariableValue(source))
    return nullptr;
  if (count <= 0 || !indices) {
    setError(source->owner, "VPI indexed access requires at least one index");
    return nullptr;
  }
  if (source->form == VPIObjectForm::SnapshotValue) {
    auto selected = source->snapshot;
    for (PLI_INT32 position = 0; position != count; ++position) {
      if (!selected->variableView ||
          !talos::reflection::findVPIIndexedAccess(selected->exactType))
        return nullptr;
      if (!selected->array) {
        selected = snapshotBitSelection(source, selected, indices[position]);
        if (!selected)
          return nullptr;
        continue;
      }
      if (selected->associative) {
        size_t ordinal = 0;
        while (ordinal != selected->indices.size() &&
               !snapshotIndexEquals(*selected->indices[ordinal],
                                    indices[position]))
          ++ordinal;
        if (ordinal == selected->indices.size())
          return nullptr;
        selected = std::shared_ptr<const VPISnapshotValue>(
            selected, selected->children[ordinal]);
        continue;
      }
      uint64_t ordinal = 0, extent = 0;
      if (!sourceIndexOrdinal(selected->arrayLeft, selected->arrayRight,
                              indices[position], ordinal, extent) ||
          ordinal >= selected->children.size())
        return nullptr;
      selected = std::shared_ptr<const VPISnapshotValue>(
          selected, selected->children[ordinal]);
    }
    return makeSnapshotHandle(source->owner, source->cursor,
                              std::move(selected));
  }
  if (source->form != VPIObjectForm::Design &&
      source->form != VPIObjectForm::Indexed)
    return nullptr;

  const uint32_t sourceType = static_cast<uint32_t>(vpiTypeForHandle(source));
  const auto *access = talos::reflection::findVPIIndexedAccess(sourceType);
  if (!access)
    return nullptr;

  if (access->accessKind ==
          talos::reflection::VPIIndexedAccessKind::RelationElement &&
      !isStoredClassEventArray(source)) {
    __vpiHandle *current = source;
    vpiHandle result = nullptr;
    bool ownsCurrent = false;
    PLI_INT32 position = 0;
    while (position != count) {
      uint32_t currentType = static_cast<uint32_t>(vpiTypeForHandle(current));
      const auto *currentAccess =
          talos::reflection::findVPIIndexedAccess(currentType);
      VPIRelationIndexInfo indexInfo{};
      size_t priorCount = current->form == VPIObjectForm::Indexed
                              ? current->selectionSteps.size()
                              : 0;
      if (!currentAccess ||
          currentAccess->accessKind !=
              talos::reflection::VPIIndexedAccessKind::RelationElement ||
          talos_rt_cached_vpi_relation_index(current->owner->context,
                                             current->cursor,
                                             &indexInfo) != TALOS_RT_OK ||
          priorCount >= indexInfo.dimensionCount) {
        if (ownsCurrent)
          current->owner->handles.erase(current->token);
        return nullptr;
      }
      size_t available = indexInfo.dimensionCount - priorCount;
      PLI_INT32 take = static_cast<PLI_INT32>(
          std::min<size_t>(available, static_cast<size_t>(count - position)));
      result = handleRelationByIndices(current, *currentAccess, take,
                                       indices + position);
      if (ownsCurrent)
        current->owner->handles.erase(current->token);
      if (!result)
        return nullptr;
      position += take;
      if (position == count)
        return result;
      current = validate(result, VPIHandleKind::Object);
      if (!current)
        return nullptr;
      ownsCurrent = true;
    }
    return result;
  }

  uint32_t rootType = sourceType;
  auto accessKind = access->accessKind;
  std::vector<VPISelectionStep> steps;
  TALOS_RT_TRY {
    if (source->form == VPIObjectForm::Indexed) {
      rootType = source->selectionRootType;
      accessKind = source->selectionAccessKind;
      if (access->accessKind != accessKind)
        return nullptr;
      steps = source->selectionSteps;
    }
    for (PLI_INT32 position = 0; position != count; ++position)
      if (!appendIndexedSelection(source, accessKind, indices[position], steps))
        return nullptr;

    const auto *rootAccess = talos::reflection::findVPIIndexedAccess(rootType);
    if (!rootAccess || rootAccess->accessKind != accessKind || steps.empty() ||
        !talos::reflection::indexedVPIResultAllowed(*rootAccess,
                                                    steps.back().exactVpiType))
      return nullptr;
    return makeIndexedHandle(source, rootType, accessKind, std::move(steps));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate indexed VPI selection",
             vpiSystem);
    return nullptr;
  }
}

bool parseHierarchicalIndex(const std::string &name, size_t begin, size_t end,
                            PLI_INT32 &result) {
  if (begin == end)
    return false;
  bool negative = name[begin] == '-';
  if (negative && ++begin == end)
    return false;
  uint64_t magnitude = 0;
  const uint64_t limit = negative ? uint64_t{INT32_MAX} + 1 : INT32_MAX;
  for (size_t position = begin; position != end; ++position) {
    char digit = name[position];
    if (digit < '0' || digit > '9')
      return false;
    unsigned value = static_cast<unsigned>(digit - '0');
    if (magnitude > (limit - value) / 10)
      return false;
    magnitude = magnitude * 10 + value;
  }
  result = negative ? magnitude == uint64_t{INT32_MAX} + 1
                          ? INT32_MIN
                          : -static_cast<PLI_INT32>(magnitude)
                    : static_cast<PLI_INT32>(magnitude);
  return true;
}

vpiHandle handleSyntheticSelectionByName(VPIState *state,
                                         const std::string &name,
                                         bool classDefinitionOrigin) {
  if (!state || name.empty())
    return nullptr;
  vpiHandle current = nullptr;
  TALOS_RT_TRY {
    talos_rt_design_cursor_v1 cursor{};
    size_t baseEnd = name.size();
    for (; baseEnd != 0; --baseEnd) {
      if (baseEnd != name.size() && name[baseEnd] != '[' &&
          name[baseEnd] != '.')
        continue;
      if (designLookupByName(state, name.substr(0, baseEnd), cursor))
        break;
    }
    if (baseEnd == 0 || baseEnd == name.size())
      return nullptr;
    talos_rt_design_info_v1 info{};
    uint32_t exactType = 0;
    if (talos_rt_cached_design_info(state->context, cursor, &info) !=
            TALOS_RT_OK ||
        talos_rt_cached_vpi_type(state->context, cursor, &exactType) !=
            TALOS_RT_OK ||
        exactType == 0 ||
        (info.capabilities & TALOS_RT_DESIGN_CAP_INTERNAL) != 0)
      return nullptr;
    current =
        makeHandle(state, cursor, exactType, false, classDefinitionOrigin);
    if (!current)
      return nullptr;
    size_t position = baseEnd;
    while (position != name.size()) {
      __vpiHandle *source = findHandle(current);
      if (!source)
        return nullptr;
      vpiHandle next = nullptr;
      if (name[position] == '[') {
        size_t close = name.find(']', position + 1);
        PLI_INT32 index = 0;
        if (close == std::string::npos ||
            !parseHierarchicalIndex(name, position + 1, close, index)) {
          state->handles.erase(source->token);
          return nullptr;
        }
        next = handleByIndices(current, 1, &index,
                               /*directNameLookup=*/true);
        position = close + 1;
      } else if (name[position] == '.') {
        size_t end = name.find_first_of(".[", position + 1);
        if (end == std::string::npos)
          end = name.size();
        if (end == position + 1) {
          state->handles.erase(source->token);
          return nullptr;
        }
        uint32_t sourceType = static_cast<uint32_t>(vpiTypeForHandle(source));
        if (!talos::reflection::findVPITraversal(
                sourceType, vpiMember,
                talos::reflection::VPITraversalMode::Iterate)) {
          state->handles.erase(source->token);
          return nullptr;
        }
        talos_rt_design_cursor_v1 semantic{};
        talos_rt_design_semantic_type_info_v1 semanticInfo{};
        if (!semanticCursorFor(source, semantic) ||
            !semanticTypeInfo(source, semantic, semanticInfo)) {
          state->handles.erase(source->token);
          return nullptr;
        }
        for (uint32_t edgeIndex = 0; edgeIndex != semanticInfo.edge_count;
             ++edgeIndex) {
          talos_rt_design_semantic_type_edge_v1 edge{};
          if (!semanticEdge(source, semantic, edgeIndex, edge))
            break;
          if (edge.role == TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER &&
              edge.name_size == end - position - 1 &&
              std::memcmp(edge.name, name.data() + position + 1,
                          static_cast<size_t>(edge.name_size)) == 0) {
            next = handleByAggregateMember(source, edgeIndex);
            break;
          }
        }
        position = end;
      } else {
        state->handles.erase(source->token);
        return nullptr;
      }
      state->handles.erase(source->token);
      if (!next)
        return nullptr;
      current = next;
    }
    return current;
  }
  TALOS_RT_CATCH_ALL {
    state->handles.erase(reinterpret_cast<uintptr_t>(current));
    setError(state, "could not resolve synthetic hierarchical VPI name",
             vpiSystem);
    return nullptr;
  }
}

size_t indexedParentPrefixCount(const __vpiHandle *handle) {
  if (!handle || handle->selectionSteps.empty() ||
      handle->exactVpiType == vpiPortBit)
    return 0;
  if (handle->selectionSteps.back().memberSelection)
    return handle->selectionSteps.size() - 1;
  if (handle->selectionSteps.back().aggregateBoundary)
    return handle->selectionSteps.size() - 1;
  const bool packed = handle->selectionSteps.back().packed;
  size_t firstInGroup = handle->selectionSteps.size() - 1;
  while (firstInGroup != 0 &&
         !handle->selectionSteps[firstInGroup - 1].memberSelection &&
         handle->selectionSteps[firstInGroup - 1].packed == packed)
    --firstInGroup;
  return firstInGroup;
}

bool isUnpackedDimension(uint32_t kind) {
  return kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
         kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
         kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE ||
         kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY ||
         kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_OPEN_ARRAY;
}

bool isEmptyDimension(uint32_t kind) {
  return kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
         kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE ||
         kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY ||
         kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_OPEN_ARRAY;
}

// A function's return relation names the existing variable declaration; it
// never denotes an invocation result or causes the function to execute.
bool functionReturnVariable(__vpiHandle *function, __vpiHandle &variable) {
  VPIRelationRange range{};
  talos_rt_design_cursor_v1 cursor{};
  uint32_t kind = 0;
  bool statement = false;
  if (talos_rt_cached_vpi_relation_range(function->owner->context,
                                         function->cursor, vpiReturn, false,
                                         &range) != TALOS_RT_OK ||
      talos_rt_cached_vpi_relation_target(function->owner->context, range.first,
                                          &cursor, &kind,
                                          &statement) != TALOS_RT_OK ||
      statement)
    return false;
  variable.owner = function->owner;
  variable.cursor = cursor;
  variable.exactVpiType = kind;
  variable.protectedObject = function->protectedObject;
  return true;
}

PLI_INT32 functionReturnProperty(__vpiHandle *function, PLI_INT32 property) {
  __vpiHandle variable;
  talos_rt_design_cursor_v1 semantic{};
  talos_rt_design_semantic_type_info_v1 type{};
  auto unavailable = [&]() {
    setError(function->owner,
             "function return property requires retained static type facts",
             vpiNotice);
    return vpiUndefined;
  };
  if (!functionReturnVariable(function, variable) ||
      !semanticCursorFor(&variable, semantic) ||
      !semanticTypeInfo(&variable, semantic, type))
    return unavailable();
  if (property == vpiSigned)
    return (type.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0;
  uint64_t width = 0;
  bool packed = (type.kind >= TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL &&
                 type.kind <= TALOS_RT_DESIGN_SEMANTIC_TIME) ||
                type.kind == TALOS_RT_DESIGN_SEMANTIC_ENUM ||
                type.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
                type.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
                type.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION;
  if (packed && talos_rt_cached_design_semantic_bit_width(
                    function->owner->context, semantic, &width) == TALOS_RT_OK)
    return static_cast<PLI_INT32>(std::min<uint64_t>(width, INT32_MAX));
  if (type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT ||
      type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION)
    return static_cast<PLI_INT32>(
        std::min<uint32_t>(type.edge_count, INT32_MAX));
  if (type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
    talos_rt_design_info_v1 info{};
    uint64_t count = 0;
    if (infoFor(&variable, info) && info.type_offset &&
        unpackedArrayElementCount(&variable, {info.type_offset}, count))
      return static_cast<PLI_INT32>(std::min<uint64_t>(count, INT32_MAX));
  }
  // In particular, a string return's length is invocation-dependent.
  return unavailable();
}

bool isDimensionForTypespec(uint32_t publicType, uint32_t semanticKind,
                            uint32_t semanticFlags,
                            bool suppressDimension = false) {
  if (suppressDimension)
    return false;
  if (publicType == vpiArrayTypespec)
    return isUnpackedDimension(semanticKind);
  if (publicType == vpiBitTypespec || publicType == vpiLogicTypespec ||
      publicType == vpiPackedArrayTypespec) {
    if (semanticKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY)
      return true;
    return (semanticFlags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0 &&
           (semanticKind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
            semanticKind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
            semanticKind == TALOS_RT_DESIGN_SEMANTIC_REG);
  }
  return false;
}

bool isDimensionForVPIObject(uint32_t publicType, uint32_t semanticKind,
                             uint32_t semanticFlags,
                             bool suppressDimension = false) {
  if (publicType == vpiIODecl) {
    if (suppressDimension)
      return false;
    if (semanticKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
        isUnpackedDimension(semanticKind))
      return true;
    return (semanticFlags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0 &&
           (semanticKind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
            semanticKind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
            semanticKind == TALOS_RT_DESIGN_SEMANTIC_REG);
  }
  if (isDimensionForTypespec(publicType, semanticKind, semanticFlags,
                             suppressDimension))
    return true;
  if (suppressDimension)
    return false;
  const auto *access = talos::reflection::findVPIIndexedAccess(publicType);
  if (!access)
    return false;
  using AccessKind = talos::reflection::VPIIndexedAccessKind;
  if (access->accessKind == AccessKind::VariableElement ||
      access->accessKind == AccessKind::NetElement) {
    // Unpacked array ranges end before their element's packed dimensions.
    // Packed variables exclude an enum base or an aggregate's implicit range.
    if (publicType == access->unpackedFallback)
      return isUnpackedDimension(semanticKind);
    return isDimensionForTypespec(vpiPackedArrayTypespec, semanticKind,
                                  semanticFlags);
  }
  return access->accessKind == AccessKind::RelationElement &&
         (semanticKind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
          semanticKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY);
}

bool relationElementSelectorForIteration(uint32_t sourceType,
                                         uint32_t requestedSelector,
                                         uint32_t &storageSelector) {
  const auto *access = talos::reflection::findVPIIndexedAccess(sourceType);
  if (!access || access->accessKind !=
                     talos::reflection::VPIIndexedAccessKind::RelationElement)
    return false;
  if (requestedSelector != access->relationSelector) {
    const auto *edge = talos::reflection::findVPITraversal(
        sourceType, requestedSelector,
        talos::reflection::VPITraversalMode::Iterate);
    if (!edge || edge->order != talos::reflection::VPITraversalOrder::Index ||
        talos::reflection::vpiObjectSets[static_cast<uint16_t>(edge->targets)]
                .kindCount != 1 ||
        !talos::reflection::vpiObjectSetContains(edge->targets,
                                                 access->terminalResult))
      return false;
  }
  storageSelector = access->relationSelector;
  return true;
}

vpiHandle makeSemanticRelation(__vpiHandle *handle, PLI_INT32 selector) {
  talos_rt_design_cursor_v1 semantic{};
  if (!semanticCursorFor(handle, semantic))
    return nullptr;
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(handle, semantic, info))
    return nullptr;
  uint32_t sourceType = static_cast<uint32_t>(vpiTypeForHandle(handle));

  if ((handle->form == VPIObjectForm::Design ||
       handle->form == VPIObjectForm::Indexed ||
       handle->form == VPIObjectForm::SnapshotValue) &&
      (selector == vpiTypespec || selector == vpiClassTypespec) &&
      (!isTypespecVPIKind(sourceType) || sourceType == vpiTypeParameter)) {
    if (sourceType == vpiRefObj) {
      VPIRelationRange range{};
      talos_rt_design_cursor_v1 actual{};
      uint32_t actualType = 0;
      bool actualStatement = false;
      if (talos_rt_cached_vpi_relation_range(handle->owner->context,
                                             handle->cursor, vpiActual, false,
                                             &range) != TALOS_RT_OK ||
          talos_rt_cached_vpi_relation_target(
              handle->owner->context, range.first, &actual, &actualType,
              &actualStatement) != TALOS_RT_OK ||
          actualStatement ||
          !talos::runtime::hasRefObjectTypespecActual(actualType))
        return nullptr;
    }
    const auto *relation = talos::reflection::findVPITraversal(
        sourceType, static_cast<uint32_t>(selector),
        talos::reflection::VPITraversalMode::Handle);
    if (!relation)
      return nullptr;
    // 37.32 detail 1: a class variable outside a lexical class definition
    // denotes its specialization, even when declared through a typedef.
    bool honorAlias =
        !handle->suppressSemanticDimension &&
        (sourceType != vpiClassVar || handle->classDefinitionOrigin);
    uint32_t targetType = info.public_vpi_kind;
    if ((honorAlias && info.alias_object.offset != 0) ||
        (info.kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE &&
         info.identity_target.offset != 0)) {
      talos_rt_design_cursor_v1 target =
          honorAlias && info.alias_object.offset != 0 ? info.alias_object
                                                      : info.identity_target;
      if (talos_rt_cached_vpi_type(handle->owner->context, target,
                                   &targetType) != TALOS_RT_OK)
        return nullptr;
    }
    if (!talos::reflection::vpiObjectSetContains(relation->targets, targetType))
      return nullptr;
    return makeTypespecHandle(handle->owner, handle->cursor, semantic,
                              honorAlias, handle->suppressSemanticDimension);
  }

  if (handle->form == VPIObjectForm::Typespec ||
      (handle->form == VPIObjectForm::Design &&
       isTypespecVPIKind(sourceType))) {
    if (!talos::reflection::findVPITraversal(
            sourceType, static_cast<uint32_t>(selector),
            talos::reflection::VPITraversalMode::Handle))
      return nullptr;
    if (selector == vpiInstance) {
      talos_rt_design_cursor_v1 instance{};
      uint32_t instanceType = 0;
      if (talos_rt_cached_design_parent(handle->owner->context, handle->cursor,
                                        &instance) != TALOS_RT_OK ||
          talos_rt_cached_vpi_type(handle->owner->context, instance,
                                   &instanceType) != TALOS_RT_OK)
        return nullptr;
      const auto *relation = talos::reflection::findVPITraversal(
          sourceType, vpiInstance, talos::reflection::VPITraversalMode::Handle);
      if (!relation || !talos::reflection::vpiObjectSetContains(
                           relation->targets, instanceType))
        return nullptr;
      return makeHandle(handle->owner, instance, instanceType);
    }
    if (selector == vpiClassDefn &&
        info.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS &&
        info.identity_target.offset != 0) {
      uint32_t targetType = 0;
      if (talos_rt_cached_vpi_type(handle->owner->context, info.identity_target,
                                   &targetType) != TALOS_RT_OK)
        return nullptr;
      const auto *relation = talos::reflection::findVPITraversal(
          sourceType, vpiClassDefn,
          talos::reflection::VPITraversalMode::Handle);
      if (!relation || !talos::reflection::vpiObjectSetContains(
                           relation->targets, targetType))
        return nullptr;
      return makeHandle(handle->owner, info.identity_target, targetType);
    }
    if (selector == vpiTypedefAlias && !handle->suppressSemanticAlias &&
        info.alias_object.offset != 0) {
      uint32_t targetType = 0;
      if (talos_rt_cached_vpi_type(handle->owner->context, info.alias_object,
                                   &targetType) != TALOS_RT_OK)
        return nullptr;
      return makeHandle(handle->owner, info.alias_object, targetType);
    }
    if (selector == vpiTypedefAlias && !handle->suppressSemanticAlias &&
        handle->form == VPIObjectForm::Design &&
        info.kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE &&
        info.identity_target.offset != 0 &&
        info.identity_target.offset != handle->cursor.offset)
      return makeHandle(handle->owner, info.identity_target,
                        vpiInterfaceTypespec);
    if (selector == vpiTypedefAlias && !handle->suppressSemanticAlias &&
        handle->form == VPIObjectForm::Design && info.name_size == 0)
      return makeTypespecHandle(handle->owner, handle->cursor, semantic, false);
    uint32_t wantedRole = 0;
    if (selector == vpiElemTypespec &&
        (info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_OPEN_ARRAY ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_OPEN_ARRAY))
      wantedRole = TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT;
    else if (selector == vpiBaseTypespec &&
             info.kind == TALOS_RT_DESIGN_SEMANTIC_ENUM)
      wantedRole = TALOS_RT_DESIGN_SEMANTIC_EDGE_ENUM_BASE;
    else if (selector == vpiIndexTypespec &&
             info.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY &&
             (info.flags & TALOS_RT_DESIGN_SEMANTIC_WILDCARD_INDEX) == 0)
      wantedRole = TALOS_RT_DESIGN_SEMANTIC_EDGE_ASSOC_INDEX;
    if (wantedRole != 0) {
      for (uint32_t ordinal = 0; ordinal != info.edge_count; ++ordinal) {
        talos_rt_design_semantic_type_edge_v1 edge{};
        if (!semanticEdge(handle, semantic, ordinal, edge))
          return nullptr;
        if (edge.role == wantedRole)
          return makeTypespecHandle(handle->owner, handle->cursor, edge.child);
      }
      return nullptr;
    }
    if (selector == vpiElemTypespec &&
        isDimensionForTypespec(sourceType, info.kind, info.flags,
                               handle->suppressSemanticDimension) &&
        (info.kind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_REG))
      return makeTypespecHandle(handle->owner, handle->cursor, semantic, false,
                                true);
    if ((selector == vpiLeftRange || selector == vpiRightRange) &&
        isDimensionForTypespec(sourceType, info.kind, info.flags,
                               handle->suppressSemanticDimension) &&
        !isEmptyDimension(info.kind)) {
      int64_t value =
          selector == vpiLeftRange ? info.range_left : info.range_right;
      return makeSemanticObjectHandle(
          handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
          semantic, selector == vpiLeftRange ? 0 : 1, vpiConstant, value);
    }
  }

  if (handle->form == VPIObjectForm::Range &&
      (selector == vpiLeftRange || selector == vpiRightRange) &&
      !isEmptyDimension(info.kind)) {
    int64_t value =
        selector == vpiLeftRange ? info.range_left : info.range_right;
    return makeSemanticObjectHandle(
        handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
        semantic, selector == vpiLeftRange ? 0 : 1, vpiConstant, value);
  }

  if (handle->form == VPIObjectForm::TypespecMember &&
      selector == vpiTypespec) {
    talos_rt_design_semantic_type_edge_v1 edge{};
    if (!semanticEdge(handle, semantic, handle->semanticEdge, edge) ||
        edge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER)
      return nullptr;
    return makeTypespecHandle(handle->owner, handle->cursor, edge.child);
  }
  return nullptr;
}

void copyUseRecipe(__vpiHandle &iterator, const __vpiHandle &source) {
  iterator.hasUse = true;
  iterator.useCursor = source.cursor;
  iterator.matchOccurrence = source.matchOccurrence;
  iterator.useType = static_cast<uint32_t>(
      vpiTypeForHandle(const_cast<__vpiHandle *>(&source)));
  iterator.useStatement = source.statement;
  iterator.useSuppressSemanticAlias = source.suppressSemanticAlias;
  iterator.useSuppressSemanticDimension = source.suppressSemanticDimension;
  iterator.useClassDefinitionOrigin = source.classDefinitionOrigin;
  iterator.useProtectedObject = source.protectedObject;
  iterator.dynamicObject = source.dynamicObject;
  iterator.dynamicIdentity = source.dynamicIdentity;
  iterator.logicalProcess = source.logicalProcess;
  iterator.frameActivation = source.frameActivation;
  iterator.localDeclarationID = source.localDeclarationID;
  iterator.expressionFrameActivation = source.expressionFrameActivation;
  iterator.useForm = source.form;
  iterator.snapshot = source.snapshot;
  iterator.useSemanticCursor = source.semanticCursor;
  iterator.useSemanticEdge = source.semanticEdge;
  iterator.useIntegralValue = source.integralValue;
  iterator.useSelectionRootType = source.selectionRootType;
  iterator.useSelectionAccessKind = source.selectionAccessKind;
  iterator.useSelectionBitOffset = source.selectionBitOffset;
  iterator.useAllocationScheme = source.allocationScheme;
  iterator.useSelectionSteps = source.selectionSteps;
}

vpiHandle makeThreadIterator(__vpiHandle *source, PLI_INT32 selector,
                             std::vector<uint64_t> processes) {
  if (processes.empty())
    return nullptr;
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = source->owner;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = selector;
    iterator->threadIterator = true;
    {
      ContextMutexLock lock(source->owner->context);
      for (uint64_t &process : processes)
        process = sourceThread(source->owner, process);
      std::sort(processes.begin(), processes.end());
      processes.erase(std::unique(processes.begin(), processes.end()),
                      processes.end());
    }
    iterator->threadItems = std::move(processes);
    copyUseRecipe(*iterator, *source);
    return keepHandle(source->owner, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate VPI thread iterator",
             vpiSystem);
    return nullptr;
  }
}

vpiHandle threadChildren(__vpiHandle *source) {
  TALOS_RT_TRY {
    std::vector<uint64_t> children;
    auto *context = source->owner->context;
    {
      ContextMutexLock lock(context);
      const uint64_t parent = source->logicalProcess;
      for (const auto &process : context->scheduledProcesses)
        if (process.instance &&
            sourceThread(source->owner, process.parent) == parent) {
          const uint64_t token =
              TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | process.token;
          if (sourceThread(source->owner, token) != parent &&
              threadIsLive(source->owner, token))
            children.push_back(token);
        }
      for (const auto &task : context->scheduledDesignTasks)
        if (!task.terminated &&
            sourceThread(source->owner, task.parent) == parent &&
            sourceThread(source->owner, task.id) != parent &&
            threadIsLive(source->owner, task.id))
          children.push_back(task.id);
      if (context->activeLogicalProcessToken &&
          sourceThread(source->owner, context->activeLogicalProcessParent) ==
              parent &&
          sourceThread(source->owner, context->activeLogicalProcessToken) !=
              parent &&
          threadIsLive(source->owner, context->activeLogicalProcessToken))
        children.push_back(context->activeLogicalProcessToken);
    }
    std::sort(children.begin(), children.end());
    children.erase(std::unique(children.begin(), children.end()),
                   children.end());
    return makeThreadIterator(source, vpiThread, std::move(children));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not snapshot VPI child threads", vpiSystem);
    return nullptr;
  }
}

void inheritExpressionContext(__vpiHandle &target, const __vpiHandle &source) {
  const uint64_t activation = source.expressionFrameActivation
                                  ? source.expressionFrameActivation
                                  : source.frameActivation;
  if (!activation)
    return;
  if (target.exactVpiType == vpiAttribute) {
    target.expressionFrameActivation = activation;
    return;
  }
  talos_rt_design_info_v1 info{};
  const bool local =
      talos_rt_cached_design_info(target.owner->context, target.cursor,
                                  &info) == TALOS_RT_OK &&
      (info.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL);
  VPIExpressionInfo expression{};
  if (!local && !target.statement &&
      talos_rt_cached_vpi_expression(target.owner->context, target.cursor,
                                     &expression) != TALOS_RT_OK)
    return;
  target.expressionFrameActivation = activation;
  if (!local)
    return;
  auto *state = target.owner;
  auto frame = state->frames.find(activation);
  std::vector<VPIFrameLocalBinding> locals;
  while (frame != state->frames.end()) {
    const auto &scope = frame->second;
    auto status = talos_rt_cached_vpi_frame_locals(
        state->context, scope.lexicalCodeUnit, scope.lexicalScope, locals);
    if (status != TALOS_RT_OK)
      return;
    for (const auto &binding : locals) {
      if (binding.declaration.offset != target.cursor.offset)
        continue;
      target.frameActivation = scope.id;
      target.localDeclarationID = binding.id;
      target.allocationScheme = vpiAutomaticScheme;
      state->hasFrameHandles = true;
      return;
    }
    // Stop at this invocation's code-unit scope, including recursive calls.
    // Caller activations cannot supply an unbound callee declaration.
    auto owner = state->frameLexicalOwners.find(scope.codeUnit);
    if (owner == state->frameLexicalOwners.end() ||
        scope.lexicalScope.offset == owner->second.second.offset)
      return;
    frame = state->frames.find(scope.parent);
  }
}

vpiHandle makeFrameLocalHandle(VPIState *state, uint64_t activation,
                               const VPIFrameLocalBinding &local) {
  auto result = makeHandle(state, local.declaration);
  if (auto *handle = findHandle(result)) {
    handle->frameActivation = activation;
    handle->localDeclarationID = local.id;
    handle->allocationScheme = vpiAutomaticScheme;
    state->hasFrameHandles = true;
  }
  return result;
}

vpiHandle frameLocalByName(__vpiHandle *source, std::string_view name) {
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

vpiHandle frameAutomatics(__vpiHandle *source) {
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
  if (locals.empty())
    return nullptr;
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = source->owner;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = vpiAutomatics;
    iterator->localIterator = true;
    iterator->localItems = std::move(locals);
    copyUseRecipe(*iterator, *source);
    iterator->allocationScheme = vpiAutomaticScheme;
    return keepHandle(source->owner, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate frame automatic iterator",
             vpiSystem);
    return nullptr;
  }
}

vpiHandle classWaitingProcesses(__vpiHandle *source) {
  if (!source->dynamicObject)
    return nullptr;
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(source->owner, "VPI waiting-process query cannot enter GC scope",
             vpiInternal);
    return nullptr;
  }
  {
    ManagedObjectLease lease;
    if (talos_rt_managed_object_acquire(
            managed.getLane(), source->dynamicObject, TALOS_RT_MANAGED_INVALID,
            &lease) != TALOS_RT_OK ||
        talos_rt_v1_object_id(source->dynamicObject) !=
            source->dynamicIdentity) {
      setError(source->owner, "invalid or reclaimed VPI class object handle");
      return nullptr;
    }
    if (talos_rt_builtin_class_kind(lease) == BuiltinClassKind::None)
      return nullptr;
  }
  // The helper acquires its own lease before taking the scheduler lock.
  // Do not carry a managed heap lease into that lock ordering.
  std::vector<uint64_t> processes;
  const auto status = talos_rt_builtin_class_waiters(
      managed.getLane(), source->dynamicObject, processes);
  if (status != TALOS_RT_OK) {
    setError(source->owner, "could not snapshot VPI waiting processes",
             status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
    return nullptr;
  }
  return makeThreadIterator(source, vpiWaitingProcesses, std::move(processes));
}

vpiHandle makeUseHandle(__vpiHandle *iterator) {
  if (iterator->interModPathIterator)
    return makeInterModPathHandle(iterator->owner,
                                  iterator->interModPathEndpoints);
  if (!iterator->hasUse)
    return nullptr;
  if (iterator->useForm == VPIObjectForm::SnapshotValue)
    return makeSnapshotHandle(iterator->owner, iterator->useCursor,
                              iterator->snapshot);
  if (iterator->useForm == VPIObjectForm::Frame)
    return makeFrameHandle(iterator->owner, iterator->frameActivation);
  if (iterator->useForm == VPIObjectForm::Thread)
    return makeThreadHandle(iterator->owner, iterator->logicalProcess);
  auto finish = [&](vpiHandle result) {
    if (result) {
      if (auto *handle = findHandle(result)) {
        handle->dynamicObject = iterator->dynamicObject;
        handle->dynamicIdentity = iterator->dynamicIdentity;
        handle->logicalProcess = iterator->logicalProcess;
        handle->frameActivation = iterator->frameActivation;
        handle->localDeclarationID = iterator->localDeclarationID;
        handle->expressionFrameActivation = iterator->expressionFrameActivation;
        handle->matchOccurrence = iterator->matchOccurrence;
        handle->allocationScheme = iterator->useAllocationScheme;
      }
    }
    return result;
  };
  if (iterator->useForm == VPIObjectForm::ClassObject) {
    // A live class object can exist without a serialized specialization.
    // Recreate its saved receiver recipe; its cursor need not name an image
    // record, and querying image protection would lose that valid identity.
    TALOS_RT_TRY {
      auto handle = std::make_unique<__vpiHandle>();
      handle->owner = iterator->owner;
      handle->form = VPIObjectForm::ClassObject;
      handle->exactVpiType = vpiClassObj;
      handle->cursor = iterator->useCursor;
      handle->semanticCursor = iterator->useSemanticCursor;
      handle->protectedObject = iterator->useProtectedObject;
      handle->dynamicObject = iterator->dynamicObject;
      handle->dynamicIdentity = iterator->dynamicIdentity;
      handle->logicalProcess = iterator->logicalProcess;
      handle->allocationScheme = iterator->useAllocationScheme;
      return keepHandle(iterator->owner, std::move(handle));
    }
    TALOS_RT_CATCH_ALL {
      setError(iterator->owner, "could not copy VPI class object iterator use",
               vpiSystem);
      return nullptr;
    }
  }
  if (iterator->useForm == VPIObjectForm::Design) {
    vpiHandle result =
        makeHandle(iterator->owner, iterator->useCursor, iterator->useType,
                   iterator->useStatement, iterator->useClassDefinitionOrigin);
    if (result) {
      if (__vpiHandle *handle = findHandle(result))
        handle->allocationScheme = iterator->useAllocationScheme;
    }
    return finish(result);
  }
  if (iterator->useForm == VPIObjectForm::Indexed) {
    TALOS_RT_TRY {
      __vpiHandle source;
      source.owner = iterator->owner;
      source.cursor = iterator->useCursor;
      source.statement = iterator->useStatement;
      source.classDefinitionOrigin = iterator->useClassDefinitionOrigin;
      source.dynamicObject = iterator->dynamicObject;
      source.dynamicIdentity = iterator->dynamicIdentity;
      source.frameActivation = iterator->frameActivation;
      source.localDeclarationID = iterator->localDeclarationID;
      source.selectionRootType = iterator->useSelectionRootType;
      source.selectionAccessKind = iterator->useSelectionAccessKind;
      source.selectionBitOffset = iterator->useSelectionBitOffset;
      source.allocationScheme = iterator->useAllocationScheme;
      source.form = VPIObjectForm::Indexed;
      source.exactVpiType = iterator->useType;
      source.selectionSteps = iterator->useSelectionSteps;
      if (source.selectionAccessKind ==
          talos::reflection::VPIIndexedAccessKind::RelationElement)
        return makeIndexedPrefix(&source, source.selectionSteps.size());
      return makeIndexedHandle(&source, iterator->useSelectionRootType,
                               iterator->useSelectionAccessKind,
                               iterator->useSelectionSteps);
    }
    TALOS_RT_CATCH_ALL {
      setError(iterator->owner, "could not copy indexed iterator use",
               vpiSystem);
      return nullptr;
    }
  }
  vpiHandle result = makeSemanticObjectHandle(
      iterator->owner, iterator->useForm, iterator->useCursor,
      iterator->useSemanticCursor, iterator->useSemanticEdge, iterator->useType,
      iterator->useIntegralValue);
  if (result) {
    __vpiHandle *handle = findHandle(result);
    if (handle)
      handle->suppressSemanticAlias = iterator->useSuppressSemanticAlias;
    if (handle)
      handle->suppressSemanticDimension =
          iterator->useSuppressSemanticDimension;
    if (handle)
      handle->allocationScheme = iterator->useAllocationScheme;
  }
  return result;
}

bool interfaceArrayExtent(__vpiHandle *source,
                          const std::vector<VPISelectionStep> &steps,
                          talos_rt_design_cursor_v1 semantic, int64_t &left,
                          int64_t &right, uint64_t &count) {
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(source, semantic, info))
    return false;
  if (info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
    uint64_t ordinal = 0;
    left = info.range_left;
    right = info.range_right;
    return sourceIndexOrdinal(left, right, left, ordinal, count);
  }
  if (info.kind != TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY &&
      info.kind != TALOS_RT_DESIGN_SEMANTIC_QUEUE)
    return false;
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
    return false;
  talos_rt_design_cursor_v1 childSemantic{}, childPhysical{};
  if (!semanticElement(source, semantic, childSemantic) ||
      talos_rt_cached_vpi_value_element_type(source->owner->context,
                                             source->cursor, childSemantic,
                                             &childPhysical) != TALOS_RT_OK) {
    setError(source->owner, "virtual-interface array layout is unavailable",
             vpiNotice);
    return false;
  }
  uint64_t word = 0;
  VPIContainerElementSnapshot metadata;
  if (!readManagedSelectionWord(source, steps, word) ||
      !sequentialContainerElement(source, semantic, word, std::nullopt,
                                  metadata))
    return false;
  if (metadata.size > INT64_MAX) {
    setError(source->owner, "virtual-interface array size exceeds VPI indices",
             vpiNotice);
    return false;
  }
  count = metadata.size;
  left = 0;
  right = count ? static_cast<int64_t>(count - 1) : -1;
  return true;
}

bool managedContainerLength(__vpiHandle *handle, uint64_t &count);

// IEEE 1800-2023 37.22 detail 1: the range of a dynamic array or queue
// dimension is [0:n-1] for its current size n, and empty while it has no
// elements. An array of virtual interfaces counts its interface selections.
bool liveArrayExtent(__vpiHandle *array, talos_rt_design_cursor_v1 semantic,
                     int64_t &left, int64_t &right, uint64_t &count) {
  if (isVirtualInterfaceSequence(array, semantic))
    return interfaceArrayExtent(array, array->selectionSteps, semantic, left,
                                right, count);
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(array, semantic, info) ||
      (info.kind != TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY &&
       info.kind != TALOS_RT_DESIGN_SEMANTIC_QUEUE) ||
      !managedContainerLength(array, count))
    return false;
  if (count > INT64_MAX) {
    setError(array->owner, "array size exceeds VPI indices", vpiNotice);
    return false;
  }
  left = 0;
  right = count ? static_cast<int64_t>(count - 1) : -1;
  return true;
}

bool liveArrayRangeBounds(__vpiHandle *range, int64_t &left, int64_t &right,
                          uint64_t &count) {
  vpiHandle use = makeUseHandle(range);
  auto *source = findHandle(use);
  bool result = source && liveArrayExtent(source, range->semanticCursor, left,
                                          right, count);
  range->owner->handles.erase(reinterpret_cast<uintptr_t>(use));
  return result;
}

// The leftmost range of a dynamic array or queue, whose bounds follow the
// array's current size each time they are queried.
vpiHandle makeLiveArrayRange(__vpiHandle *source,
                             talos_rt_design_cursor_v1 semantic) {
  TALOS_RT_TRY {
    auto range = std::make_unique<__vpiHandle>();
    range->owner = source->owner;
    range->kind = VPIHandleKind::Object;
    range->form = VPIObjectForm::Range;
    range->cursor = source->cursor;
    range->semanticCursor = semantic;
    range->exactVpiType = vpiRange;
    range->liveArrayRange = true;
    range->allocationScheme = source->allocationScheme;
    range->protectedObject = source->protectedObject;
    range->classDefinitionOrigin = source->classDefinitionOrigin;
    range->selectionSteps = source->selectionSteps;
    copyUseRecipe(*range, *source);
    return keepHandle(source->owner, std::move(range));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate a live array range", vpiSystem);
    return nullptr;
  }
}

bool collectInterfaceArraySelections(
    __vpiHandle *source,
    std::vector<std::vector<VPISelectionStep>> &selections) {
  talos_rt_design_cursor_v1 semantic{};
  if (!semanticCursorFor(source, semantic) ||
      !isVirtualInterfaceSequence(source, semantic))
    return false;
  TALOS_RT_TRY {
    struct Pending {
      talos_rt_design_cursor_v1 semantic;
      std::vector<VPISelectionStep> steps;
    };
    std::vector<Pending> pending;
    pending.push_back({semantic, source->selectionSteps});
    while (!pending.empty()) {
      Pending current = std::move(pending.back());
      pending.pop_back();
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(source, current.semantic, info))
        return false;
      if (info.kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE) {
        selections.push_back(std::move(current.steps));
        continue;
      }
      if (info.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY) {
        std::vector<std::shared_ptr<const VPIAssociativeSelection>> keys;
        talos_rt_design_cursor_v1 child{};
        if (!semanticElement(source, current.semantic, child) ||
            !interfaceAssociativeKeys(source, current.steps, current.semantic,
                                      keys))
          return false;
        for (size_t ordinal = keys.size(); ordinal != 0;) {
          auto selected = current.steps;
          if (!appendInterfaceAssociativeSelection(source, current.semantic,
                                                   keys[--ordinal], selected))
            return false;
          pending.push_back({child, std::move(selected)});
        }
        continue;
      }
      int64_t left = 0, right = 0;
      uint64_t count = 0;
      if (!interfaceArrayExtent(source, current.steps, current.semantic, left,
                                right, count))
        return false;
      talos_rt_design_cursor_v1 child{};
      if (!semanticElement(source, current.semantic, child))
        return false;
      for (uint64_t ordinal = count; ordinal != 0;) {
        --ordinal;
        __int128 index = left <= right ? static_cast<__int128>(left) + ordinal
                                       : static_cast<__int128>(left) - ordinal;
        if (index < INT64_MIN || index > INT64_MAX)
          return false;
        auto selected = current.steps;
        if (!appendIndexedSelection(
                source,
                talos::reflection::VPIIndexedAccessKind::VariableElement,
                static_cast<int64_t>(index), selected))
          return false;
        pending.push_back({child, std::move(selected)});
      }
    }
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner,
             "could not snapshot virtual-interface array indices", vpiSystem);
    return false;
  }
}

struct VPIFixedArrayShape {
  std::vector<std::pair<int64_t, int64_t>> dimensions;
  uint64_t count = 1;
  uint32_t elementTypespec = 0;
};

bool fixedArrayShape(__vpiHandle *source, VPIFixedArrayShape &shape) {
  talos_rt_design_cursor_v1 semantic{};
  if (!semanticCursorFor(source, semantic))
    return false;
  TALOS_RT_TRY {
    for (;;) {
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(source, semantic, info))
        return false;
      if (info.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
        shape.elementTypespec = semanticTypespecKind(source->owner, semantic);
        return shape.elementTypespec != 0;
      }
      uint64_t ordinal = 0, extent = 0;
      if (!sourceIndexOrdinal(info.range_left, info.range_right,
                              info.range_left, ordinal, extent) ||
          shape.count > UINT64_MAX / extent)
        return false;
      shape.count *= extent;
      shape.dimensions.emplace_back(info.range_left, info.range_right);
      talos_rt_design_cursor_v1 element{};
      if (!semanticElement(source, semantic, element))
        return false;
      semantic = element;
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not inspect VPI array dimensions",
             vpiSystem);
    return false;
  }
}

bool netArrayShape(__vpiHandle *source, VPIFixedArrayShape &shape) {
  if (!fixedArrayShape(source, shape))
    return false;
  if (std::any_of(
          source->selectionSteps.begin(), source->selectionSteps.end(),
          [](const VPISelectionStep &step) { return step.memberSelection; }))
    return true;

  // IEEE 1800-2023 6.6.7. A user-defined nettype's array value is one net.
  // The declaration's dimensions precede the nettype's dimensions in the
  // semantic shape. Its existing vpiTypespec relation identifies the suffix.
  const auto *context = source->owner->context;
  VPIRelationRange range{};
  auto status = talos_rt_cached_vpi_relation_range(context, source->cursor,
                                                   vpiTypespec, false, &range);
  if (status == TALOS_RT_EOF)
    return true;
  talos_rt_design_cursor_v1 nettype{};
  uint32_t kind = 0;
  bool statement = false;
  if (status != TALOS_RT_OK ||
      talos_rt_cached_vpi_relation_target(context, range.first, &nettype, &kind,
                                          &statement) != TALOS_RT_OK)
    return false;
  if (kind != vpiNettypeDecl)
    return true;

  talos_rt_design_cursor_v1 semantic{};
  if (talos_rt_cached_design_semantic_root(context, nettype, &semantic) !=
      TALOS_RT_OK)
    return false;
  size_t dimensions = 0;
  for (;;) {
    talos_rt_design_semantic_type_info_v1 info{};
    if (!semanticTypeInfo(source, semantic, info))
      return false;
    if (info.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY)
      break;
    if (++dimensions > shape.dimensions.size() ||
        !semanticElement(source, semantic, semantic))
      return false;
  }
  for (; dimensions != 0; --dimensions) {
    auto [left, right] = shape.dimensions.back();
    uint64_t ordinal = 0, extent = 0;
    if (!sourceIndexOrdinal(left, right, left, ordinal, extent))
      return false;
    shape.count /= extent;
    shape.dimensions.pop_back();
  }
  return true;
}

bool flatIteratorShape(__vpiHandle *source, PLI_INT32 selector,
                       VPIFixedArrayShape &shape) {
  return selector == vpiNet ? netArrayShape(source, shape)
                            : fixedArrayShape(source, shape);
}

vpiHandle makeFlatArrayElement(__vpiHandle *source, uint64_t ordinal,
                               const VPIFixedArrayShape &shape) {
  if (shape.dimensions.empty() || ordinal >= shape.count ||
      shape.dimensions.size() > INT32_MAX)
    return nullptr;
  TALOS_RT_TRY {
    std::vector<PLI_INT32> indices;
    indices.reserve(shape.dimensions.size());
    uint64_t remaining = shape.count;
    for (auto [left, right] : shape.dimensions) {
      uint64_t unused = 0, extent = 0;
      if (!sourceIndexOrdinal(left, right, left, unused, extent))
        return nullptr;
      remaining /= extent;
      uint64_t offset = ordinal / remaining;
      ordinal %= remaining;
      __int128 index = left <= right ? static_cast<__int128>(left) + offset
                                     : static_cast<__int128>(left) - offset;
      if (index < INT32_MIN || index > INT32_MAX)
        return nullptr;
      indices.push_back(static_cast<PLI_INT32>(index));
    }
    return handleByIndices(reinterpret_cast<vpiHandle>(source->token),
                           static_cast<PLI_INT32>(indices.size()),
                           indices.data());
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not select flattened VPI array element",
             vpiSystem);
    return nullptr;
  }
}

vpiHandle makeSemanticIterator(__vpiHandle *source, PLI_INT32 selector) {
  talos_rt_design_cursor_v1 semantic{};
  if (!semanticCursorFor(source, semantic))
    return nullptr;
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(source, semantic, info))
    return nullptr;
  VPISemanticIteratorKind kind = VPISemanticIteratorKind::None;
  uint32_t sourceType = static_cast<uint32_t>(vpiTypeForHandle(source));
  if (!talos::reflection::findVPITraversal(
          sourceType, static_cast<uint32_t>(selector),
          talos::reflection::VPITraversalMode::Iterate))
    return nullptr;
  // 36.12.1 Table 36-10 details 2 and 6: vpiMemoryWord iterates an array's
  // elements exactly as vpiReg does.
  const bool variableElements = selector == vpiReg || selector == vpiMemoryWord;
  const bool netElements = sourceType == vpiNetArray && selector == vpiNet;
  if (variableElements && sourceType == vpiRegArray &&
      isVirtualInterfaceSequence(source, semantic)) {
    TALOS_RT_TRY {
      auto iterator = std::make_unique<__vpiHandle>();
      iterator->owner = source->owner;
      iterator->kind = VPIHandleKind::Iterator;
      iterator->iteratorType = selector;
      iterator->semanticIterator =
          VPISemanticIteratorKind::LiveInterfaceElements;
      if (!collectInterfaceArraySelections(source,
                                           iterator->liveArraySelections) ||
          iterator->liveArraySelections.empty())
        return nullptr;
      copyUseRecipe(*iterator, *source);
      return keepHandle(source->owner, std::move(iterator));
    }
    TALOS_RT_CATCH_ALL {
      setError(source->owner,
               "could not allocate virtual-interface array iterator",
               vpiSystem);
      return nullptr;
    }
  }
  if ((variableElements || selector == vpiVarSelect) &&
      isManagedArrayKind(info.kind)) {
    noticeManagedElementsUnavailable(source->owner);
    return nullptr;
  }
  // A var select (IEEE 1800-2023 37.17 detail 7, 37.19) is an element
  // selected by an expression. Talos does not create var select objects for
  // array elements yet; vpiReg iterates the elements themselves.
  if (selector == vpiVarSelect) {
    setError(source->owner,
             "var select objects of an array are not available through VPI",
             vpiNotice);
    return nullptr;
  }
  uint32_t relationSelector = 0;
  VPIFixedArrayShape shape;
  if (isStoredClassEventArray(source) &&
      relationElementSelectorForIteration(sourceType, selector,
                                          relationSelector) &&
      fixedArrayShape(source, shape) && !shape.dimensions.empty())
    kind = VPISemanticIteratorKind::FlatElements;
  else if ((variableElements || netElements) &&
           info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
    // IEEE 1800-2023 37.16 detail 32 and 37.17 details 9 and 26. Walk
    // across all unpacked dimensions, keeping each packed leaf intact.
    if (variableElements && hasManagedArrayDimensionBelow(source, semantic)) {
      // The leaves of int fa[2][] are inside the dynamic arrays.
      noticeManagedElementsUnavailable(source->owner);
      return nullptr;
    }
    shape = {};
    if (!flatIteratorShape(source, selector, shape) || shape.dimensions.empty())
      return nullptr;
    // 38.23: an iteration with no objects is NULL, not an empty iterator, so
    // the first element must be selectable before the iterator exists.
    vpiHandle first = makeFlatArrayElement(source, 0, shape);
    if (!first)
      return nullptr;
    source->owner->handles.erase(reinterpret_cast<uintptr_t>(first));
    kind = VPISemanticIteratorKind::FlatElements;
  } else if (selector == vpiRange &&
             isDimensionForVPIObject(sourceType, info.kind, info.flags,
                                     source->suppressSemanticDimension))
    kind = VPISemanticIteratorKind::Ranges;
  else if (selector == vpiTypespecMember &&
           (info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION))
    kind = VPISemanticIteratorKind::TypespecMembers;
  else if ((selector == vpiElement || selector == vpiBit) &&
           (info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
            ((info.kind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
              info.kind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
              info.kind == TALOS_RT_DESIGN_SEMANTIC_REG) &&
             (info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0)))
    kind = VPISemanticIteratorKind::Elements;
  else if (selector == vpiMember &&
           (info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION))
    kind = VPISemanticIteratorKind::ObjectMembers;
  if (kind == VPISemanticIteratorKind::None)
    return nullptr;
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = source->owner;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = selector;
    iterator->semanticIterator = kind;
    iterator->cursor = source->cursor;
    iterator->semanticCursor = semantic;
    iterator->exactVpiType = sourceType;
    iterator->suppressSemanticDimension = source->suppressSemanticDimension;
    if (kind == VPISemanticIteratorKind::FlatElements)
      iterator->flatMemberCount = shape.count;
    copyUseRecipe(*iterator, *source);
    return keepHandle(source->owner, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate semantic VPI iterator",
             vpiSystem);
    return nullptr;
  }
}

bool checkedWordCount(uint64_t width, uint64_t bitsPerWord, size_t &count) {
  if (width == 0 || bitsPerWord == 0)
    return false;
  uint64_t words = (width - 1) / bitsPerWord + 1;
  if (words > std::numeric_limits<size_t>::max())
    return false;
  count = static_cast<size_t>(words);
  return true;
}

bool isShortRealVPIType(PLI_INT32 type) {
  return type == vpiShortRealVar || type == vpiShortRealNet;
}

bool decodeRealBits(__vpiHandle *handle, PLI_INT32 type, uint64_t width,
                    uint64_t bits, double &result) {
  bool shortReal = isShortRealVPIType(type);
  bool real = type == vpiRealVar || type == vpiRealNet;
  if (!shortReal && !real) {
    talos_rt_design_cursor_v1 cursor{};
    talos_rt_design_semantic_type_info_v1 semantic{};
    if (semanticCursorFor(handle, cursor) &&
        talos_rt_cached_design_semantic_type_info(
            handle->owner->context, cursor, &semantic) == TALOS_RT_OK) {
      shortReal = semantic.kind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL;
      real = semantic.kind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
             semantic.kind == TALOS_RT_DESIGN_SEMANTIC_REALTIME;
    }
  }
  if (shortReal) {
    if (width != 32) {
      setError(handle->owner, "shortreal VPI object does not have 32 bits",
               vpiInternal);
      return false;
    }
    uint32_t shortBits = static_cast<uint32_t>(bits);
    float value = 0;
    std::memcpy(&value, &shortBits, sizeof(value));
    result = value;
    return true;
  }
  if (real) {
    if (width != 64) {
      setError(handle->owner, "real VPI object does not have 64 bits",
               vpiInternal);
      return false;
    }
    std::memcpy(&result, &bits, sizeof(result));
    return true;
  }
  setError(handle->owner,
           "vpiRealVal conversion is not implemented for non-real objects",
           vpiNotice);
  return false;
}

bool encodeRealBits(__vpiHandle *handle, PLI_INT32 type, uint64_t width,
                    double source, uint64_t &result) {
  if (isShortRealVPIType(type)) {
    if (width != 32) {
      setError(handle->owner, "shortreal VPI object does not have 32 bits",
               vpiInternal);
      return false;
    }
    float value = static_cast<float>(source);
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    result = bits;
    return true;
  }
  if (type == vpiRealVar || type == vpiRealNet) {
    if (width != 64) {
      setError(handle->owner, "real VPI object does not have 64 bits",
               vpiInternal);
      return false;
    }
    std::memcpy(&result, &source, sizeof(result));
    return true;
  }
  setError(handle->owner,
           "vpiRealVal conversion is not implemented for non-real objects",
           vpiNotice);
  return false;
}

talos_rt_status readFrameReference(VPIState *state,
                                   const VPIFrameReference &reference,
                                   talos_rt_design_cursor_v1 declaration,
                                   const talos_rt_design_info_v1 &info,
                                   uint64_t firstBit, uint64_t bitWidth,
                                   uint64_t *value, uint64_t *unknown) {
  TALOS_RT_TRY {
    if (!info.bit_width || info.bit_width > UINT64_MAX - 7 ||
        firstBit > info.bit_width || bitWidth > info.bit_width - firstBit)
      return TALOS_RT_INVALID_ARGUMENT;
    auto *context = state->context;
    if (reference.kind <= 1) {
      auto status = reference.kind == 0
                        ? talos_rt_vpi_automatic_validate(
                              context, reference.payload, info.bit_width)
                        : talos_rt_vpi_state_validate(
                              context, reference.payload, info.bit_width);
      if (status != TALOS_RT_OK || !value)
        return status;
      return reference.kind == 0
                 ? talos_rt_vpi_automatic_read(
                       context, reference.payload, firstBit, bitWidth,
                       reinterpret_cast<uint8_t *>(value),
                       reinterpret_cast<uint8_t *>(unknown))
                 : talos_rt_vpi_state_read(
                       context, reference.payload, firstBit, bitWidth,
                       reinterpret_cast<uint8_t *>(value),
                       reinterpret_cast<uint8_t *>(unknown));
    }
    ManagedExecutionScope managed(context);
    if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
      return TALOS_RT_INVALID_LIFECYCLE;
    ManagedObjectLease lease;
    auto status = talos_rt_managed_object_acquire(
        managed.getLane(), reference.owner,
        reference.kind == 2 ? TALOS_RT_MANAGED_CLASS
                            : TALOS_RT_MANAGED_REFERENCE_PATH,
        &lease);
    if (status != TALOS_RT_OK ||
        talos_rt_v1_object_id(reference.owner) != reference.identity)
      return TALOS_RT_INVALID_HANDLE;
    talos_rt_design_type_info_v1 type{};
    if (talos_rt_cached_design_type_info(context, {info.type_offset}, &type) !=
        TALOS_RT_OK)
      return TALOS_RT_INVALID_DESIGN;
    bool fourState = (type.flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
    uint64_t planeSize = (info.bit_width + 7) / 8;
    const uint8_t *sourceValue = nullptr, *sourceUnknown = nullptr;
    std::vector<uint8_t> copiedValue, copiedUnknown;
    if (reference.kind == 2) {
      if (reference.payload > lease.extent ||
          planeSize > (lease.extent - reference.payload) / (fourState ? 2 : 1))
        return TALOS_RT_INVALID_ARGUMENT;
      if (!value)
        return TALOS_RT_OK;
      sourceValue = lease.object + reference.payload;
      sourceUnknown = fourState ? sourceValue + planeSize : nullptr;
    } else {
      // Path access takes its own lease. The active lane and validated weak
      // identity protect this query without retaining the path afterward.
      lease = ManagedObjectLease{};
      const talos_rt_element_type_v1 *element = nullptr;
      status = talos_rt_reference_path_element(reference.owner, &element);
      talos_rt_design_cursor_v1 semantic{};
      VPIValueLayoutOwner layout;
      if (status == TALOS_RT_OK)
        status = talos_rt_cached_design_semantic_root(context, declaration,
                                                      &semantic);
      if (status == TALOS_RT_OK)
        status = talos_rt_cached_vpi_value_layout_owner(context, declaration,
                                                        &layout);
      if (status == TALOS_RT_OK)
        status =
            talos_rt_vpi_element_matches(context, layout, semantic, element);
      if (status != TALOS_RT_OK)
        return status;
      if (element->value_size < planeSize || element->value_size > SIZE_MAX)
        return TALOS_RT_LAYOUT_MISMATCH;
      planeSize = element->value_size;
      fourState = (element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
      copiedValue.resize(planeSize);
      if (fourState)
        copiedUnknown.resize(planeSize);
      uint32_t present = 0;
      status = talos_rt_v1_reference_path_load(
          reference.owner, copiedValue.data(),
          fourState ? copiedUnknown.data() : nullptr, &present);
      if (status != TALOS_RT_OK || !present)
        return status != TALOS_RT_OK ? status : TALOS_RT_INVALID_HANDLE;
      if (!value)
        return TALOS_RT_OK;
      sourceValue = copiedValue.data();
      sourceUnknown = fourState ? copiedUnknown.data() : nullptr;
    }
    for (uint64_t bit = 0; bit != bitWidth; ++bit) {
      const uint64_t source = firstBit + bit, mask = uint64_t{1} << (bit % 64);
      if ((sourceValue[source / 8] >> (source % 8)) & 1)
        value[bit / 64] |= mask;
      if (unknown && sourceUnknown &&
          ((sourceUnknown[source / 8] >> (source % 8)) & 1))
        unknown[bit / 64] |= mask;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

talos_rt_status readFrameLocalBits(__vpiHandle *handle,
                                   talos_rt_design_cursor_v1 cursor,
                                   uint64_t firstBit, uint64_t bitWidth,
                                   uint64_t *value, uint64_t *unknown) {
  talos_rt_design_info_v1 info{};
  if (talos_rt_cached_design_info(handle->owner->context, cursor, &info) !=
          TALOS_RT_OK ||
      !(info.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL))
    return TALOS_RT_EOF;
  auto frame = handle->owner->frames.find(handle->frameActivation);
  if (!handle->localDeclarationID || frame == handle->owner->frames.end()) {
    setError(handle->owner, "automatic declaration requires a live frame",
             vpiNotice);
    return TALOS_RT_INVALID_HANDLE;
  }
  auto bound = frame->second.localReferences.find(handle->localDeclarationID);
  if (bound == frame->second.localReferences.end()) {
    setError(handle->owner,
             "automatic variable has not been bound in this activation",
             vpiNotice);
    return TALOS_RT_INVALID_HANDLE;
  }
  auto status = readFrameReference(handle->owner, bound->second, cursor, info,
                                   firstBit, bitWidth, value, unknown);
  if (status != TALOS_RT_OK)
    setError(handle->owner, "automatic variable storage is no longer available",
             vpiNotice);
  return status;
}

talos_rt_status readClassMemberBits(__vpiHandle *handle,
                                    talos_rt_design_cursor_v1 cursor,
                                    uint64_t firstBit, uint64_t bitWidth,
                                    uint64_t *value, uint64_t *unknown) {
  auto localStatus =
      readFrameLocalBits(handle, cursor, firstBit, bitWidth, value, unknown);
  if (localStatus != TALOS_RT_EOF)
    return localStatus;
  VPIClassMemberBinding member{};
  talos_rt_status status =
      talos_rt_cached_vpi_class_member(handle->owner->context, cursor, &member);
  if (status != TALOS_RT_OK)
    return status;
  if (member.isMethod || handle->classDefinitionOrigin ||
      (!member.isStatic && !handle->dynamicObject)) {
    setError(handle->owner, "class member has no readable actual", vpiNotice);
    return TALOS_RT_INVALID_HANDLE;
  }
  if (member.isStatic)
    return member.backingStorage.offset
               ? talos_rt_read_design_slice(handle->owner->context,
                                            member.backingStorage, firstBit,
                                            bitWidth, value, unknown)
               : TALOS_RT_INVALID_HANDLE;

  ManagedExecutionScope managed(handle->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
    return TALOS_RT_INVALID_LIFECYCLE;
  ManagedObjectLease lease;
  if (talos_rt_managed_object_acquire(managed.getLane(), handle->dynamicObject,
                                      TALOS_RT_MANAGED_CLASS,
                                      &lease) != TALOS_RT_OK ||
      talos_rt_v1_object_id(handle->dynamicObject) != handle->dynamicIdentity)
    return TALOS_RT_INVALID_HANDLE;
  const auto *descriptor =
      talos_rt_managed_object_class_descriptor(handle->dynamicObject);
  while (descriptor && descriptor->class_id != member.classID)
    descriptor = descriptor->base;
  if (!descriptor)
    return TALOS_RT_INVALID_HANDLE;

  talos_rt_design_info_v1 root{};
  talos_rt_design_type_info_v1 type{};
  if (talos_rt_cached_design_info(handle->owner->context, cursor, &root) !=
          TALOS_RT_OK ||
      talos_rt_cached_design_type_info(
          handle->owner->context, {root.type_offset}, &type) != TALOS_RT_OK ||
      firstBit > root.bit_width || bitWidth > root.bit_width - firstBit)
    return TALOS_RT_INVALID_DESIGN;
  const uint64_t planeSize = root.bit_width / 8 + (root.bit_width % 8 != 0);
  const bool fourState = (type.flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
  if (member.byteOffset > lease.extent ||
      planeSize > (lease.extent - member.byteOffset) / (fourState ? 2 : 1))
    return TALOS_RT_INVALID_DESIGN;
  const uint8_t *bytes = lease.object + member.byteOffset;
  for (uint64_t bit = 0; bit != bitWidth; ++bit) {
    uint64_t sourceBit = firstBit + bit;
    uint64_t mask = uint64_t{1} << (bit % 64);
    if ((bytes[sourceBit / 8] >> (sourceBit % 8)) & 1)
      value[bit / 64] |= mask;
    if (fourState && unknown &&
        ((bytes[planeSize + sourceBit / 8] >> (sourceBit % 8)) & 1))
      unknown[bit / 64] |= mask;
  }
  return TALOS_RT_OK;
}

// Every tag and selected value comes from one coherent copy of the storage
// segment. A managed-array hop starts a new segment, copied by the existing
// container snapshot helper; later offsets are relative to that copy.
talos_rt_status readTaggedSelection(__vpiHandle *source,
                                    const std::vector<VPISelectionStep> &steps,
                                    uint64_t firstBit, uint64_t bitWidth,
                                    uint64_t *value, uint64_t *unknown) {
  if (steps.empty())
    return TALOS_RT_EOF;
  TALOS_RT_TRY {
    struct Tag {
      uint64_t offset, width, expected;
    };
    struct Segment {
      std::vector<Tag> tags;
      uint64_t offset = 0, width = 0;
      const VPISelectionStep *transition = nullptr;
      talos_rt_design_cursor_v1 semantic{};
    };
    talos_rt_design_info_v1 root{};
    talos_rt_design_cursor_v1 semantic{};
    if (talos_rt_cached_design_info(source->owner->context, source->cursor,
                                    &root) != TALOS_RT_OK)
      return TALOS_RT_INVALID_DESIGN;
    const auto semanticStatus = talos_rt_cached_design_semantic_root(
        source->owner->context, source->cursor, &semantic);
    if (semanticStatus != TALOS_RT_OK && semanticStatus != TALOS_RT_EOF)
      return TALOS_RT_INVALID_DESIGN;
    talos_rt_design_cursor_v1 physical{root.type_offset};
    uint64_t offset = 0;
    bool hasTag = false;
    std::vector<Segment> segments(1);
    for (const auto &step : steps) {
      if (step.memberSelection) {
        talos_rt_design_type_info_v1 parent{};
        if (talos_rt_cached_design_type_info(source->owner->context, physical,
                                             &parent) != TALOS_RT_OK)
          return TALOS_RT_INVALID_DESIGN;
        if (parent.kind == TALOS_RT_DESIGN_TYPE_UNION &&
            (parent.flags & TALOS_RT_DESIGN_TYPE_TAGGED)) {
          if (!parent.tag_bits || parent.tag_bits > 64 ||
              parent.tag_bits > parent.bit_width ||
              parent.bit_width > UINT64_MAX - offset || step.index < 0)
            return TALOS_RT_INVALID_DESIGN;
          hasTag = true;
          const bool packed = parent.flags & TALOS_RT_DESIGN_TYPE_PACKED;
          segments.back().tags.push_back(
              {offset + parent.bit_width - parent.tag_bits, parent.tag_bits,
               static_cast<uint64_t>(step.index) + (packed ? 0 : 1)});
        }
      }
      if (step.managedContainer) {
        segments.back().offset = offset;
        segments.back().width = 64;
        segments.back().transition = &step;
        segments.back().semantic = semantic;
        segments.emplace_back();
      }
      offset = step.bitOffset;
      physical = step.physicalType;
      semantic = step.semanticType;
    }
    if (!hasTag)
      return TALOS_RT_EOF;
    segments.back().offset = firstBit;
    segments.back().width = bitWidth;
    ManagedExecutionScope managed(source->owner->context);
    if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
      return TALOS_RT_INVALID_LIFECYCLE;
    std::vector<uint64_t> rootValue, rootUnknown;
    std::vector<uint8_t> payload;
    const talos_rt_element_type_v1 *element = nullptr;
    for (size_t index = 0; index != segments.size(); ++index) {
      const auto &segment = segments[index];
      if (!segment.width || segment.width > UINT64_MAX - segment.offset)
        return TALOS_RT_INVALID_DESIGN;
      uint64_t start = segment.offset, end = start + segment.width;
      for (const auto &tag : segment.tags) {
        start = std::min(start, tag.offset);
        end = std::max(end, tag.offset + tag.width);
      }
      if (!index) {
        size_t count = 0;
        if (!checkedWordCount(end - start, 64, count))
          return TALOS_RT_OUT_OF_RESOURCES;
        rootValue.assign(count, 0);
        rootUnknown.assign(count, 0);
        auto status =
            readClassMemberBits(source, source->cursor, start, end - start,
                                rootValue.data(), rootUnknown.data());
        if (status == TALOS_RT_EOF)
          status = talos_rt_read_design_slice(
              source->owner->context, source->cursor, start, end - start,
              rootValue.data(), rootUnknown.data());
        if (status != TALOS_RT_OK)
          return status;
      } else if (!element || !element->value_size ||
                 end / 8 + (end % 8 != 0) > element->value_size ||
                 element->value_size >
                     payload.size() /
                         ((element->flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2
                                                                         : 1)) {
        return TALOS_RT_INVALID_DESIGN;
      }
      auto bit = [&](uint64_t at, bool unknownPlane) {
        if (!index) {
          const auto &plane = unknownPlane ? rootUnknown : rootValue;
          at -= start;
          return (plane[at / 64] >> (at % 64)) & 1;
        }
        if (unknownPlane && !(element->flags & TALOS_RT_ELEMENT_FOUR_STATE))
          return uint64_t{0};
        uint64_t byte = at / 8 + (unknownPlane ? element->value_size : 0);
        return uint64_t{(payload[byte] >> (at % 8)) & 1u};
      };
      for (const auto &tag : segment.tags) {
        uint64_t actual = 0, unknownTag = 0;
        for (uint64_t i = 0; i != tag.width; ++i) {
          actual |= bit(tag.offset + i, false) << i;
          unknownTag |= bit(tag.offset + i, true) << i;
        }
        if (unknownTag || actual != tag.expected) {
          setError(source->owner, "tagged union member is not currently active",
                   vpiNotice);
          return TALOS_RT_INVALID_ARGUMENT;
        }
      }
      if (!segment.transition) {
        for (uint64_t i = 0; i != bitWidth; ++i) {
          value[i / 64] |= bit(firstBit + i, false) << (i % 64);
          if (unknown)
            unknown[i / 64] |= bit(firstBit + i, true) << (i % 64);
        }
        return TALOS_RT_OK;
      }
      uint64_t word = 0, unknownWord = 0;
      for (uint64_t i = 0; i != 64; ++i) {
        word |= bit(segment.offset + i, false) << i;
        unknownWord |= bit(segment.offset + i, true) << i;
      }
      VPIContainerElementSnapshot selected;
      const auto &step = *segment.transition;
      bool found = !unknownWord;
      if (found && step.associativeKey)
        found = readInterfaceAssociativeElement(
            source, segment.semantic, word, *step.associativeKey,
            selected.value, &selected.element);
      else if (found)
        found = step.index >= 0 &&
                sequentialContainerElement(source, segment.semantic, word,
                                           static_cast<uint64_t>(step.index),
                                           selected);
      if (!found) {
        if (!source->owner->errorLevel)
          setError(source->owner,
                   "selected managed array element is unavailable", vpiNotice);
        return TALOS_RT_INVALID_HANDLE;
      }
      payload = std::move(selected.value);
      element = selected.element;
    }
    return TALOS_RT_INVALID_DESIGN;
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not inspect tagged union selection",
             vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
}

bool readManagedSelectionWord(__vpiHandle *source,
                              const std::vector<VPISelectionStep> &steps,
                              uint64_t &word) {
  word = 0;
  uint64_t guardedUnknown = 0;
  const auto guarded = readTaggedSelection(
      source, steps, steps.empty() ? 0 : steps.back().bitOffset, 64, &word,
      &guardedUnknown);
  if (guarded != TALOS_RT_EOF)
    return guarded == TALOS_RT_OK && guardedUnknown == 0;
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
    return false;
  TALOS_RT_TRY {
    std::vector<uint8_t> payload;
    bool enteredContainer = false;
    auto readAt = [&](uint64_t bitOffset, uint64_t &result) {
      result = 0;
      if (enteredContainer) {
        if (bitOffset > UINT64_MAX - 64 ||
            (bitOffset + 63) / 8 >= payload.size())
          return false;
        for (uint64_t bit = 0; bit != 64; ++bit)
          result |= static_cast<uint64_t>((payload[(bitOffset + bit) / 8] >>
                                           ((bitOffset + bit) % 8)) &
                                          1)
                    << bit;
        return true;
      }
      uint64_t unknown = 0;
      auto status = readClassMemberBits(source, source->cursor, bitOffset, 64,
                                        &result, &unknown);
      if (status == TALOS_RT_EOF)
        status =
            talos_rt_read_design_slice(source->owner->context, source->cursor,
                                       bitOffset, 64, &result, &unknown);
      return status == TALOS_RT_OK && unknown == 0;
    };
    talos_rt_design_cursor_v1 semantic{};
    if (talos_rt_cached_design_semantic_root(
            source->owner->context, source->cursor, &semantic) != TALOS_RT_OK)
      return false;
    uint64_t offset = 0;
    for (const auto &step : steps) {
      if (step.managedContainer) {
        uint64_t container = 0;
        VPIContainerElementSnapshot selected;
        bool found = readAt(offset, container);
        if (found && step.associativeKey)
          found = readInterfaceAssociativeElement(source, semantic, container,
                                                  *step.associativeKey,
                                                  selected.value);
        else if (found)
          found = step.index >= 0 &&
                  sequentialContainerElement(source, semantic, container,
                                             static_cast<uint64_t>(step.index),
                                             selected);
        if (!found) {
          if (!source->owner->errorLevel)
            setError(source->owner,
                     "virtual-interface array selection is no longer present",
                     vpiNotice);
          return false;
        }
        payload = std::move(selected.value);
        enteredContainer = true;
      }
      offset = step.bitOffset;
      semantic = step.semanticType;
    }
    if (!readAt(offset, word)) {
      setError(source->owner, "virtual-interface array state read failed",
               vpiNotice);
      return false;
    }
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not inspect virtual-interface array",
             vpiSystem);
    return false;
  }
}

bool readValue(__vpiHandle *, const VPIValueSource &, std::vector<uint64_t> &,
               std::vector<uint64_t> &);

std::shared_ptr<VPISnapshotValue>
snapshotMailboxValue(__vpiHandle *, talos_rt_gc_lane_v1 *,
                     talos_rt_design_cursor_v1,
                     const talos_rt_element_type_v1 &, const uint8_t *, bool);

/// Read a variable or member selection from the current backing object. The
/// parent may be an unpacked array or queue, which has no whole-object VPI
/// value. Keep its declaration instead of evaluating it as an operand.
bool readExpressionSelection(__vpiHandle *handle,
                             talos_rt_design_cursor_v1 node,
                             const VPIExpressionInfo &expression,
                             std::optional<int64_t> index, bool fourState,
                             std::vector<uint64_t> &value,
                             std::vector<uint64_t> &unknown) {
  __vpiHandle parent;
  parent.owner = handle->owner;
  auto *context = parent.owner->context;
  if (talos_rt_cached_vpi_expression_operand(context, node, 0, &parent.cursor,
                                             &parent.exactVpiType) !=
      TALOS_RT_OK)
    return false;
  inheritExpressionContext(parent, *handle);
  auto missingElement = [&]() {
    // IEEE 1800-2023 7.4.5: invalid array indices read the element default.
    if (fourState) {
      std::fill(unknown.begin(), unknown.end(), UINT64_MAX);
      if (unsigned tail = expression.bitWidth % 64)
        unknown.back() = (uint64_t{1} << tail) - 1;
    }
    return true;
  };
  const auto *access =
      talos::reflection::findVPIIndexedAccess(parent.exactVpiType);
  if (!access)
    return false;
  std::vector<VPISelectionStep> steps;
  if (expression.kind != vpiVarSelect) {
    if (!appendAggregateMemberSelection(&parent, access->accessKind,
                                        expression.code - 1, steps))
      return false;
  } else {
    if (!index)
      return missingElement();
    talos_rt_design_cursor_v1 semantic{};
    talos_rt_design_semantic_type_info_v1 type{};
    if (!semanticCursorFor(&parent, semantic) ||
        !semanticTypeInfo(&parent, semantic, type))
      return false;
    if (type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
      uint64_t ordinal = 0, extent = 0;
      if (!sourceIndexOrdinal(type.range_left, type.range_right, *index,
                              ordinal, extent))
        return missingElement();
      if (!appendIndexedSelection(&parent, access->accessKind, *index, steps))
        return false;
    } else {
      if (*index < 0)
        return missingElement();
      ManagedExecutionScope managed(context);
      if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
        return false;
      uint64_t word = 0;
      if (!readManagedSelectionWord(&parent, {}, word))
        return false;
      VPIContainerElementSnapshot selected;
      if (!sequentialContainerElement(&parent, semantic, word, *index,
                                      selected))
        return parent.owner->errorLevel == 0 && missingElement();
      if (!selected.element)
        return false;
      auto element = snapshotMailboxValue(
          &parent, managed.getLane(), expression.semantic, *selected.element,
          selected.value.data(), /*variableView=*/true);
      if (!element || !element->integral ||
          element->bitWidth != expression.bitWidth)
        return false;
      value = std::move(element->value);
      unknown = std::move(element->unknown);
      return true;
    }
  }
  const auto &step = steps.back();
  if (step.bitWidth != expression.bitWidth)
    return false;
  auto status =
      readTaggedSelection(&parent, steps, step.bitOffset, step.bitWidth,
                          value.data(), unknown.data());
  if (status == TALOS_RT_EOF)
    status = readClassMemberBits(&parent, parent.cursor, step.bitOffset,
                                 step.bitWidth, value.data(), unknown.data());
  if (status == TALOS_RT_EOF)
    status =
        talos_rt_read_design_slice(context, parent.cursor, step.bitOffset,
                                   step.bitWidth, value.data(), unknown.data());
  return status == TALOS_RT_OK;
}

bool knownExpressionInteger(__vpiHandle *handle,
                            talos_rt_design_cursor_v1 semanticCursor,
                            uint64_t width, const std::vector<uint64_t> &value,
                            const std::vector<uint64_t> &unknown,
                            int64_t &out) {
  if (!width || value.empty())
    return false;
  for (uint64_t word : unknown)
    if (word)
      return false;
  talos_rt_design_semantic_type_info_v1 semantic{};
  if (talos_rt_cached_design_semantic_type_info(
          handle->owner->context, semanticCursor, &semantic) != TALOS_RT_OK)
    return false;
  bool signedValue = (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0;
  bool negative =
      signedValue && ((value[(width - 1) / 64] >> ((width - 1) % 64)) & 1);
  for (uint64_t bit = 64; bit < width; ++bit)
    if (bool((value[bit / 64] >> (bit % 64)) & 1) != negative)
      return false;
  uint64_t bits = value[0];
  if (width < 64 && negative)
    bits |= UINT64_MAX << width;
  if ((bits >> 63) != uint64_t(negative))
    return false;
  out = static_cast<int64_t>(bits);
  return true;
}

// Known limitation: IEEE 1800-2023 37.3.5 requires vpi_get_value to fully
// evaluate an expression with side effects, but Talos cannot evaluate a source
// call on demand. A call has a value only when elaboration retained its
// result; otherwise reading it reports a notice instead of a value.
bool unretainedCallValue(__vpiHandle *handle) {
  const auto type = vpiTypeForHandle(handle);
  if (handle->form != VPIObjectForm::Design ||
      !talos::reflection::isVPIFunctionCall(type))
    return false;
  VPIExpressionInfo expression{};
  if (type == vpiSysFuncCall &&
      talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                     &expression) == TALOS_RT_OK &&
      talos::reflection::vpiTimeQuery(expression.kind, expression.code) !=
          talos::reflection::VPITimeQuery::None)
    return false;
  VPIFrozenValue frozen{};
  if (talos_rt_cached_vpi_frozen_value(handle->owner->context, handle->cursor,
                                       &frozen) == TALOS_RT_OK)
    return false;
  setError(handle->owner,
           "source function call has no retained invocation result", vpiNotice);
  return true;
}

struct VPIExpressionPhase {
  uint32_t operand;
  talos_rt_design_cursor_v1 semantic{};
  uint64_t width = 0;
  bool hasAlternatives = false;
};

bool readExpressionValue(__vpiHandle *handle, const VPIExpressionInfo &rootInfo,
                         std::vector<uint64_t> &value,
                         std::vector<uint64_t> &unknown,
                         VPIExpressionPhase *phase = nullptr) {
  if (rootInfo.sourceOnly &&
      !talos::reflection::isVPIZeroReplication(rootInfo.kind, rootInfo.code,
                                               rootInfo.sourceFlags)) {
    setError(handle->owner, "source expression has no elaborated result value",
             vpiNotice);
    return false;
  }
  struct Evaluated {
    VPIExpressionInfo info{};
    talos_rt_design_cursor_v1 semantic{};
    uint64_t width = 0;
    talos::reflection::VPIIntegralExpressionShape shape;
    std::vector<uint64_t> value, unknown;
    bool floating = false;
    bool phaseTypeChanged = false;
  };
  struct Pending {
    talos_rt_design_cursor_v1 cursor;
    VPIExpressionInfo info;
    uint32_t next = 0;
    std::vector<talos_rt_design_cursor_v1> children;
  };
  TALOS_RT_TRY {
    std::unordered_map<uint64_t, Evaluated> results;
    std::vector<Pending> pending;
    pending.push_back({handle->cursor, rootInfo, 0, {}});
    auto setShape = [&](Evaluated &result) {
      talos_rt_design_semantic_type_info_v1 semantic{};
      if (talos_rt_cached_design_semantic_type_info(handle->owner->context,
                                                    result.semantic,
                                                    &semantic) != TALOS_RT_OK)
        return false;
      result.shape = {
          result.width, bool(semantic.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED),
          bool(semantic.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE),
          result.info.kind == vpiOperation ? result.info.code : 0};
      result.floating = semantic.kind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
                        semantic.kind == TALOS_RT_DESIGN_SEMANTIC_REALTIME;
      return true;
    };
    auto readLeaf = [&](talos_rt_design_cursor_v1 cursor, uint32_t kind) {
      __vpiHandle leaf;
      leaf.owner = handle->owner;
      leaf.cursor = cursor;
      leaf.exactVpiType = kind;
      leaf.classDefinitionOrigin = handle->classDefinitionOrigin;
      leaf.dynamicObject = handle->dynamicObject;
      leaf.dynamicIdentity = handle->dynamicIdentity;
      inheritExpressionContext(leaf, *handle);
      if (unretainedCallValue(&leaf))
        return false;
      const auto *policy = valuePolicyFor(&leaf);
      VPIValueSource source{};
      Evaluated result;
      if (!policy || !valueSourceFor(&leaf, *policy, source) ||
          !valueRequirementsSatisfied(&leaf, source, *policy) ||
          !readValue(&leaf, source, result.value, result.unknown))
        return false;
      result.width = source.info.bit_width;
      result.semantic = source.semanticCursor;
      if (!setShape(result))
        return false;
      results.emplace(cursor.offset, std::move(result));
      return true;
    };
    auto integer = [&](const Evaluated &operand, int64_t &out) {
      return knownExpressionInteger(handle, operand.semantic, operand.width,
                                    operand.value, operand.unknown, out);
    };
    while (!pending.empty()) {
      Pending &current = pending.back();
      using talos::reflection::VPITimeQuery;
      auto timeQuery =
          talos::reflection::vpiTimeQuery(current.info.kind, current.info.code);
      bool sourceCall =
          talos::reflection::isVPILexicalFunctionCall(current.info.kind);
      bool liveSelection = current.info.kind == vpiVarSelect ||
                           talos::reflection::isVPIExpressionMember(
                               current.info.kind, current.info.code);
      bool minTypMax = current.info.kind == vpiOperation &&
                       current.info.code == vpiMinTypMaxOp;
      uint32_t activeOperand =
          minTypMax
              ? talos::reflection::vpiMinTypMaxOperand(current.info.sourceFlags)
              : 0;
      uint32_t operandCount =
          sourceCall ? 0 : (minTypMax ? 1 : current.info.operandCount);
      if (current.next != operandCount) {
        talos_rt_design_cursor_v1 child{};
        uint32_t kind = 0;
        uint32_t operand = current.next;
        if (minTypMax) {
          operand = phase ? phase->operand : activeOperand;
          if (phase)
            phase->hasAlternatives = true;
        }
        ++current.next;
        if (talos_rt_cached_vpi_expression_operand(
                handle->owner->context, current.cursor, operand, &child,
                &kind) != TALOS_RT_OK)
          return false;
        current.children.push_back(child);
        if ((liveSelection && operand == 0) || results.count(child.offset))
          continue;
        VPIExpressionInfo expression{};
        if (talos_rt_cached_vpi_expression(handle->owner->context, child,
                                           &expression) == TALOS_RT_OK)
          pending.push_back({child, expression, 0, {}});
        else if (!readLeaf(child, kind))
          return false;
        continue;
      }
      if (talos::reflection::isVPIZeroReplication(
              current.info.kind, current.info.code, current.info.sourceFlags)) {
        // The retained operands have been read once. They contribute no bits.
        results.emplace(current.cursor.offset, Evaluated{});
        pending.pop_back();
        continue;
      }
      Evaluated result;
      result.info = current.info;
      result.width = current.info.bitWidth;
      result.semantic = current.info.semantic;
      if (!setShape(result))
        return false;
      auto child = [&](size_t index) -> const Evaluated & {
        return results.at(current.children[index].offset);
      };
      if (minTypMax && phase && phase->operand != activeOperand) {
        // The image retains the elaborated phase's type on the operation.
        // Keep the requested alternative's exact source width and type.
        const auto &selected = child(0);
        bool typeChanged = selected.width != result.width ||
                           selected.shape.isSigned != result.shape.isSigned ||
                           selected.shape.fourState != result.shape.fourState ||
                           selected.floating != result.floating;
        result = selected;
        result.info = current.info;
        result.shape.operation = current.info.code;
        result.phaseTypeChanged = typeChanged;
        results.emplace(current.cursor.offset, std::move(result));
        pending.pop_back();
        continue;
      }
      // The elaborated phase determined the types of surrounding operators.
      // A different operand type can change their context.
      if (phase) {
        bool changed = std::any_of(
            current.children.begin(), current.children.end(), [&](auto cursor) {
              return results.at(cursor.offset).phaseTypeChanged;
            });
        if (changed) {
          // Binary64 arithmetic still has its original context if one
          // operand remains real. The other operand is self-determined.
          bool hasRealOperand = std::any_of(
              current.children.begin(), current.children.end(),
              [&](auto cursor) { return results.at(cursor.offset).floating; });
          if (!result.floating || minTypMax || !hasRealOperand)
            return false;
        }
      }
      size_t words = 0;
      if (!checkedWordCount(result.width, 64, words))
        return false;
      result.value.assign(words, 0);
      result.unknown.assign(words, 0);
      auto copyBit = [&](const Evaluated &source, uint64_t from, uint64_t to) {
        if ((source.value[from / 64] >> (from % 64)) & 1)
          result.value[to / 64] |= UINT64_C(1) << (to % 64);
        if ((source.unknown[from / 64] >> (from % 64)) & 1)
          result.unknown[to / 64] |= UINT64_C(1) << (to % 64);
      };
      if (liveSelection) {
        int64_t index = 0;
        auto knownIndex =
            current.info.kind == vpiVarSelect && integer(child(1), index)
                ? std::optional<int64_t>(index)
                : std::nullopt;
        if (!readExpressionSelection(handle, current.cursor, current.info,
                                     knownIndex, result.shape.fourState,
                                     result.value, result.unknown)) {
          if (!handle->owner->errorLevel)
            setError(handle->owner, "VPI selection value is unavailable",
                     vpiNotice);
          return false;
        }
      } else if (timeQuery != VPITimeQuery::None) {
        __vpiHandle time;
        time.owner = handle->owner;
        time.cursor = current.cursor;
        time.exactVpiType = vpiSysFuncCall;
        auto scope = timeScopeFor(&time);
        int32_t precision = 0;
        if (!scope || !globalTimeExponent(time.owner, precision)) {
          if (!time.owner->errorLevel)
            setError(time.owner, "simulation time query has no time scale",
                     vpiNotice);
          return false;
        }
        uint64_t scale = 1;
        for (int32_t exponent = precision; exponent < scope->timeUnit;
             ++exponent) {
          if (scale > UINT64_MAX / 10)
            return false;
          scale *= 10;
        }
        uint64_t ticks = time.owner->context->schedulerTime;
        if (timeQuery == VPITimeQuery::Realtime) {
          double scaled = static_cast<double>(ticks) / static_cast<double>(scale);
          std::memcpy(result.value.data(), &scaled, sizeof(scaled));
        } else {
          // 20.3.1 and 20.3.2: round to the nearest local time unit without
          // overflowing during rounding, then keep the low bits for $stime.
          uint64_t rounded = ticks / scale +
                             (ticks % scale >= scale / 2 + scale % 2);
          result.value.front() = timeQuery == VPITimeQuery::Stime
                                     ? static_cast<uint32_t>(rounded)
                                     : rounded;
        }
      } else if (current.info.kind == vpiConstant || sourceCall) {
        VPIFrozenValue frozen{};
        if (talos_rt_cached_vpi_frozen_value(
                handle->owner->context, current.cursor, &frozen) != TALOS_RT_OK)
          return false;
        uint64_t bytes = (result.width + 7) / 8;
        bool floatingLiteral =
            talos::reflection::isVPIFloatingLiteral(frozen.kindAndFlags);
        for (uint64_t byte = 0; byte != bytes; ++byte) {
          result.value[byte / 8] |= uint64_t{frozen.payload[byte]}
                                    << ((byte % 8) * 8);
          if (!floatingLiteral)
            result.unknown[byte / 8] |= uint64_t{frozen.payload[bytes + byte]}
                                        << ((byte % 8) * 8);
        }
      } else if (minTypMax && result.floating) {
        // Both nodes have the exact floating type. Carry the selected bits
        // through the operation without a numeric conversion.
        result.value.front() = child(0).value.front();
      } else if (minTypMax) {
        const auto &selected = child(0);
        talos::designbytecode::Logic input{
            static_cast<uint32_t>(selected.width),
            selected.shape.fourState,
            {},
            {}};
        input.value.assign(selected.value.size(), 0);
        input.unknown.assign(selected.unknown.size(), 0);
        std::copy(selected.value.begin(), selected.value.end(),
                  input.value.begin());
        std::copy(selected.unknown.begin(), selected.unknown.end(),
                  input.unknown.begin());
        auto evaluated = talos::vpiexpression::resized(input, result.width,
                                                       selected.shape.isSigned,
                                                       result.shape.fourState);
        result.value = std::move(evaluated.value).takeVector();
        result.unknown = std::move(evaluated.unknown).takeVector();
      } else if (result.floating) {
        if (current.children.size() == 1) {
          uint64_t bits = child(0).value.front();
          result.value.front() = current.info.code == vpiMinusOp
                                     ? bits ^ (UINT64_C(1) << 63)
                                     : bits;
        } else {
          if (child(0).width > UINT32_MAX || child(1).width > UINT32_MAX)
            return false;
          // IEEE 1800-2023 6.12.1 and 11.8.2. Convert each integral operand
          // at its own width and signedness, interpreting each X/Z bit as 0.
          auto asReal = [](const Evaluated &operand) {
            if (operand.floating) {
              double real;
              std::memcpy(&real, operand.value.data(), sizeof(real));
              return real;
            }
            talos::designbytecode::Logic bits{};
            bits.width = static_cast<uint32_t>(operand.width);
            bits.value.assign(operand.value.size(), 0);
            bits.unknown.assign(operand.value.size(), 0);
            for (size_t word = 0; word != operand.value.size(); ++word)
              bits.value[word] = operand.value[word] & ~operand.unknown[word];
            return talos::designbytecode::integerToDouble(
                std::move(bits), operand.shape.isSigned);
          };
          double lhs = asReal(child(0)), rhs = asReal(child(1));
          double real;
          switch (current.info.code) {
          case vpiAddOp:
            real = lhs + rhs;
            break;
          case vpiSubOp:
            real = lhs - rhs;
            break;
          case vpiMultOp:
            real = lhs * rhs;
            break;
          case vpiDivOp:
            real = lhs / rhs;
            break;
          case vpiPowerOp:
            real = std::pow(lhs, rhs);
            break;
          default:
            return false;
          }
          std::memcpy(result.value.data(), &real, sizeof(real));
        }
      } else if (current.info.kind == vpiOperation) {
        if (current.info.code != vpiConcatOp &&
            current.info.code != vpiMultiConcatOp) {
          using talos::designbytecode::Logic;
          std::array<Logic, 3> values{};
          std::array<talos::reflection::VPIIntegralExpressionShape, 3> shapes{};
          if (current.children.size() > values.size())
            return false;
          for (size_t index = 0; index != current.children.size(); ++index) {
            const auto &input = child(index);
            shapes[index] = input.shape;
            Logic &logic = values[index];
            logic.width = static_cast<uint32_t>(input.width);
            logic.fourState = input.shape.fourState;
            logic.value.assign(input.value.size(), 0);
            logic.unknown.assign(input.unknown.size(), 0);
            std::copy(input.value.begin(), input.value.end(),
                      logic.value.begin());
            std::copy(input.unknown.begin(), input.unknown.end(),
                      logic.unknown.begin());
          }
          Logic evaluated = talos::vpiexpression::evaluate(
              current.info.code, result.shape, values, shapes);
          result.value = std::move(evaluated.value).takeVector();
          result.unknown = std::move(evaluated.unknown).takeVector();
        } else {
          bool repeat = current.info.code == vpiMultiConcatOp;
          int64_t repetitions = 1;
          if (repeat && (!integer(child(0), repetitions) || repetitions <= 0))
            return false;
          uint64_t repetitionWidth = 0;
          for (size_t index = repeat; index != current.children.size();
               ++index) {
            uint64_t width = child(index).width;
            if (width > result.width - repetitionWidth)
              return false;
            repetitionWidth += width;
          }
          if (!repetitionWidth || result.width % repetitionWidth ||
              uint64_t(repetitions) != result.width / repetitionWidth)
            return false;
          uint64_t destination = 0;
          for (int64_t repetition = 0; repetition != repetitions; ++repetition)
            for (size_t index = current.children.size();
                 index != size_t(repeat);) {
              const auto &operand = child(--index);
              for (uint64_t bit = 0; bit != operand.width; ++bit)
                copyBit(operand, bit, destination++);
            }
        }
      } else {
        const auto &parent = child(0);
        talos_rt_design_semantic_type_info_v1 semantic{};
        if (talos_rt_cached_design_semantic_type_info(handle->owner->context,
                                                      parent.semantic,
                                                      &semantic) != TALOS_RT_OK)
          return false;
        bool hasRange =
            (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0;
        bool ascending = hasRange && semantic.range_left < semantic.range_right;
        int64_t right = hasRange ? semantic.range_right : 0;
        bool bitSelect =
            talos::reflection::isVPIBitSelection(current.info.kind);
        int64_t base = 0, rightBound = 0;
        bool available = integer(child(1), base) &&
                         (bitSelect || integer(child(2), rightBound));
        bool indexed = current.info.kind == vpiIndexedPartSelect;
        __int128 first = indexed || bitSelect
                             ? static_cast<__int128>(base)
                             : static_cast<__int128>(rightBound);
        if (indexed && current.info.code == 1 && ascending)
          first += result.width - 1;
        if (indexed && current.info.code == 2 && !ascending)
          first -= result.width - 1;
        bool fourState =
            (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0;
        for (uint64_t bit = 0; bit != result.width; ++bit) {
          __int128 sourceIndex = ascending ? first - bit : first + bit;
          __int128 offset = ascending
                                ? static_cast<__int128>(right) - sourceIndex
                                : sourceIndex - static_cast<__int128>(right);
          if (!available || offset < 0 || offset >= parent.width) {
            if (fourState)
              result.unknown[bit / 64] |= UINT64_C(1) << (bit % 64);
          } else
            copyBit(parent, static_cast<uint64_t>(offset), bit);
        }
      }
      uint64_t cursor = current.cursor.offset;
      results.emplace(cursor, std::move(result));
      pending.pop_back();
    }
    auto result = results.find(handle->cursor.offset);
    if (result == results.end())
      return false;
    if (phase) {
      phase->semantic = result->second.semantic;
      phase->width = result->second.width;
    }
    value = std::move(result->second.value);
    unknown = std::move(result->second.unknown);
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "expression value evaluation is unavailable",
             vpiNotice);
    return false;
  }
}

bool readValue(__vpiHandle *handle, const VPIValueSource &source,
               std::vector<uint64_t> &value, std::vector<uint64_t> &unknown) {
  if (source.primitiveValue) {
    constexpr uint16_t negative = (uint16_t{1} << 7) - 1;
    constexpr uint16_t zero = uint16_t{1} << 7;
    constexpr uint16_t positive =
        ((uint16_t{1} << 15) - 1) & ~(negative | zero);
    bool hasNegative = source.primitiveStrength & negative;
    bool hasZero = source.primitiveStrength & zero;
    bool hasPositive = source.primitiveStrength & positive;
    bool z = hasZero && !hasNegative && !hasPositive;
    bool u = z || (hasNegative + hasZero + hasPositive) != 1;
    TALOS_RT_TRY {
      value.assign(1, z || (!u && hasPositive));
      unknown.assign(1, u);
      return true;
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI primitive value buffer is out of memory",
               vpiSystem);
      return false;
    }
  }
  VPIExpressionInfo expression{};
  // Constant calls read their frozen result through the packed value path.
  if (source.form == VPIObjectForm::Design &&
      talos_rt_cached_vpi_expression(handle->owner->context, source.cursor,
                                     &expression) == TALOS_RT_OK &&
      (!talos::reflection::isVPILexicalFunctionCall(source.exactType) ||
       talos::reflection::vpiTimeQuery(expression.kind, expression.code) !=
           talos::reflection::VPITimeQuery::None))
    return readExpressionValue(handle, expression, value, unknown);
  if (source.form == VPIObjectForm::SnapshotValue) {
    if (!handle->snapshot->readable) {
      setError(handle->owner, "snapshot member has no readable value",
               vpiNotice);
      return false;
    }
    TALOS_RT_TRY {
      value = handle->snapshot->value;
      unknown = handle->snapshot->unknown;
      return true;
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI snapshot value buffer is out of memory",
               vpiSystem);
      return false;
    }
  }
  const auto &info = source.info;
  if (info.bit_width == 0 || info.kind == TALOS_RT_DESIGN_RECORD_DRIVER) {
    setError(handle->owner,
             "VPI value access requires readable storage or net");
    return false;
  }
  size_t limbs = 0;
  if (!checkedWordCount(info.bit_width, 64, limbs)) {
    setError(handle->owner, "VPI value width exceeds host capacity", vpiSystem);
    return false;
  }
  TALOS_RT_TRY {
    value.assign(limbs, 0);
    unknown.assign(limbs, 0);
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "VPI value buffer is out of memory", vpiSystem);
    return false;
  }
  if (source.form == VPIObjectForm::IntegralConstant) {
    value[0] = static_cast<uint64_t>(handle->integralValue);
    return true;
  }
  if (source.form == VPIObjectForm::Indexed &&
      source.cursor.offset == handle->cursor.offset) {
    const auto guarded = readTaggedSelection(
        handle, handle->selectionSteps, source.selectionBitOffset,
        info.bit_width, value.data(), unknown.data());
    if (guarded != TALOS_RT_EOF) {
      if (guarded != TALOS_RT_OK && !handle->owner->errorLevel)
        setError(handle->owner, "tagged union value read failed", vpiNotice);
      return guarded == TALOS_RT_OK;
    }
  }
  if (source.form == VPIObjectForm::Design) {
    VPIFrozenValue frozen{};
    talos_rt_status frozenStatus = talos_rt_cached_vpi_frozen_value(
        handle->owner->context, source.cursor, &frozen);
    if (frozenStatus == TALOS_RT_OK) {
      bool immutableReal = frozen.kindAndFlags ==
                           uint32_t(talos::reflection::FrozenValueKind::Real);
      if ((!immutableReal &&
           (frozen.kindAndFlags & talos::reflection::frozenValueKindMask) !=
               static_cast<uint32_t>(
                   talos::reflection::FrozenValueKind::Packed)) ||
          frozen.bitWidth != info.bit_width ||
          frozen.payloadSize !=
              ((info.bit_width + 7) / 8) * (immutableReal ? 1 : 2)) {
        setError(handle->owner, "invalid immutable VPI value metadata",
                 vpiInternal);
        return false;
      }
      uint64_t planeBytes = (info.bit_width + 7) / 8;
      for (uint64_t byte = 0; byte != planeBytes; ++byte) {
        size_t word = static_cast<size_t>(byte / 8);
        unsigned shift = static_cast<unsigned>((byte % 8) * 8);
        value[word] |= uint64_t{frozen.payload[byte]} << shift;
        if (!immutableReal)
          unknown[word] |= uint64_t{frozen.payload[planeBytes + byte]} << shift;
      }
      return true;
    }
  }
  talos_rt_status memberStatus =
      readClassMemberBits(handle, source.cursor, source.selectionBitOffset,
                          info.bit_width, value.data(), unknown.data());
  if (memberStatus != TALOS_RT_EOF) {
    if (memberStatus != TALOS_RT_OK && !handle->owner->errorLevel)
      setError(handle->owner, "VPI class member read failed", vpiInternal);
    return memberStatus == TALOS_RT_OK;
  }
  if (source.form == VPIObjectForm::Indexed) {
    if (talos_rt_read_design_slice(
            handle->owner->context, source.cursor, source.selectionBitOffset,
            info.bit_width, value.data(), unknown.data()) != TALOS_RT_OK) {
      setError(handle->owner, "VPI indexed design read failed");
      return false;
    }
    return true;
  }
  talos_rt_status status =
      talos_rt_v1_design_read(handle->owner->context, source.cursor,
                              value.data(), unknown.data(), info.bit_width);
  if (status != TALOS_RT_OK) {
    setError(handle->owner, "VPI design read failed");
    return false;
  }
  return true;
}

bool readManagedStateWord(__vpiHandle *handle,
                          const talos_rt_design_info_v1 &info,
                          VPIObjectForm form, talos_rt_design_cursor_v1 cursor,
                          uint64_t selectionBitOffset, uint64_t &word) {
  if (form == VPIObjectForm::SnapshotValue &&
      handle->snapshot->exactType == vpiClassVar &&
      handle->snapshot->bitWidth == 64) {
    if (!handle->snapshot->readable) {
      setError(handle->owner, "snapshot member has no readable class reference",
               vpiNotice);
      return false;
    }
    if (handle->snapshot->object) {
      ManagedExecutionScope managed(handle->owner->context);
      if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
        setError(handle->owner, "snapshot query cannot enter GC scope",
                 vpiInternal);
        return false;
      }
      ManagedObjectLease lease;
      if (talos_rt_managed_object_acquire(
              managed.getLane(), handle->snapshot->object,
              TALOS_RT_MANAGED_INVALID, &lease) != TALOS_RT_OK ||
          talos_rt_v1_object_id(handle->snapshot->object) !=
              handle->snapshot->identity) {
        setError(handle->owner, "snapshot references a reclaimed class object",
                 vpiNotice);
        return false;
      }
    }
    word = handle->snapshot->value[0];
    return true;
  }
  talos_rt_design_type_info_v1 type{};
  if (info.type_offset == 0 ||
      talos_rt_cached_design_type_info(
          handle->owner->context, {info.type_offset}, &type) != TALOS_RT_OK ||
      type.kind != TALOS_RT_DESIGN_TYPE_SCALAR || type.bit_width != 64 ||
      info.bit_width != 64 ||
      (form != VPIObjectForm::Design && form != VPIObjectForm::Indexed)) {
    setError(handle->owner, "invalid managed VPI storage representation",
             vpiInternal);
    return false;
  }
  if (form == VPIObjectForm::Indexed &&
      std::any_of(
          handle->selectionSteps.begin(), handle->selectionSteps.end(),
          [](const VPISelectionStep &step) { return step.managedContainer; }))
    return readManagedSelectionWord(handle, handle->selectionSteps, word);
  uint64_t unknown = 0;
  word = 0;
  if (form == VPIObjectForm::Indexed &&
      cursor.offset == handle->cursor.offset) {
    const auto guarded =
        readTaggedSelection(handle, handle->selectionSteps, selectionBitOffset,
                            64, &word, &unknown);
    if (guarded != TALOS_RT_EOF) {
      if ((guarded != TALOS_RT_OK || unknown) && !handle->owner->errorLevel)
        setError(handle->owner, "tagged union reference read failed",
                 vpiNotice);
      return guarded == TALOS_RT_OK && !unknown;
    }
  }
  talos_rt_status status = readClassMemberBits(
      handle, cursor, selectionBitOffset, 64, &word, &unknown);
  if (status != TALOS_RT_OK && status != TALOS_RT_EOF)
    return false;
  if (status == TALOS_RT_EOF)
    status = form == VPIObjectForm::Indexed
                 ? talos_rt_read_design_slice(handle->owner->context, cursor,
                                              selectionBitOffset, 64, &word,
                                              &unknown)
                 : talos_rt_v1_design_read(handle->owner->context, cursor,
                                           &word, &unknown, 64);
  if (status != TALOS_RT_OK) {
    if (!handle->owner->errorLevel)
      setError(handle->owner, "managed VPI state read failed", vpiInternal);
    return false;
  }
  if (unknown != 0) {
    setError(handle->owner, "managed VPI state contains unknown bits",
             vpiInternal);
    return false;
  }
  if (type.flags != 0) {
    setError(handle->owner, "invalid managed VPI storage representation",
             vpiInternal);
    return false;
  }
  return true;
}

bool readManagedStateWord(__vpiHandle *handle, uint64_t &word) {
  talos_rt_design_info_v1 info{};
  if (!infoFor(handle, info))
    return false;
  return readManagedStateWord(handle, info, handle->form, handle->cursor,
                              handle->selectionBitOffset, word);
}

// The current element count of the dynamic array, queue or associative array
// that `handle` denotes, read from the managed container its storage
// references. An array that was never allocated is empty.
bool managedContainerLength(__vpiHandle *handle, uint64_t &count) {
  talos_rt_context *context = handle->owner->context;
  ContextTransaction transaction(context);
  ManagedExecutionScope managed(context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(handle->owner, "dynamic array VPI query cannot enter GC scope",
             vpiInternal);
    return false;
  }
  uint64_t word = 0;
  if (!readManagedStateWord(handle, word))
    return false;
  count = 0;
  if (!word)
    return true;
  auto *object =
      reinterpret_cast<talos_rt_object_v1 *>(static_cast<uintptr_t>(word));
  if (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(object)) != word ||
      !talos_rt_managed_object_belongs_to(context, object)) {
    setError(handle->owner, "invalid dynamic array reference", vpiInternal);
    return false;
  }
  count = talos_rt_v1_container_size(object);
  return true;
}

// IEEE 1800-2023 37.17 detail 9: the number of variables in a dynamic array,
// queue or associative array is its current element count. A multidimensional
// array with such a dimension (int q[$][2], int fa[2][]) is reported as
// unavailable.
bool managedArrayElementCount(__vpiHandle *handle,
                              talos_rt_design_cursor_v1 semantic,
                              uint64_t &count) {
  talos_rt_design_cursor_v1 child{};
  talos_rt_design_semantic_type_info_v1 childType{};
  if (!semanticElement(handle, semantic, child) ||
      !semanticTypeInfo(handle, child, childType))
    return false;
  if (childType.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
      isManagedArrayKind(childType.kind)) {
    setError(handle->owner,
             "vpiSize of a multidimensional array with a dynamic, queue or "
             "associative dimension is not available",
             vpiNotice);
    return false;
  }
  return managedContainerLength(handle, count);
}

bool readManagedStateWord(__vpiHandle *handle, const VPIValueSource &source,
                          uint64_t &word) {
  return readManagedStateWord(handle, source.info, source.form, source.cursor,
                              source.selectionBitOffset, word);
}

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
                         uint64_t selectionBitOffset, PLI_INT32 &length) {
  ContextTransaction transaction(handle->owner->context);
  ManagedExecutionScope managed(handle->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(handle->owner, "managed string VPI query cannot enter GC scope",
             vpiInternal);
    return false;
  }
  uint64_t string = 0;
  if (!readManagedStateWord(handle, info, form, cursor, selectionBitOffset,
                            string))
    return false;
  if (talos_rt_v1_gc_candidate_root(handle->owner->context, string,
                                    TALOS_RT_MANAGED_ROOT_KIND_STRING) !=
      string) {
    setError(handle->owner, "invalid managed string in VPI design state",
             vpiInternal);
    return false;
  }
  ScopedManagedWordRoot root(managed.getLane(), &string);
  if (root.getStatus() != TALOS_RT_OK ||
      talos_rt_validate_string(handle->owner->context, string) != TALOS_RT_OK) {
    setError(handle->owner, "invalid managed string in VPI design state",
             vpiInternal);
    return false;
  }
  length = static_cast<PLI_INT32>(std::min<uint64_t>(
      talos_rt_v1_string_length(static_cast<talos_rt_string_v1>(string)),
      INT32_MAX));
  return true;
}

bool logicBit(const std::vector<uint64_t> &plane, uint64_t bit) {
  return (plane[static_cast<size_t>(bit / 64)] & (uint64_t{1} << (bit % 64))) !=
         0;
}

void setLogicBit(std::vector<uint64_t> &plane, uint64_t bit) {
  plane[static_cast<size_t>(bit / 64)] |= uint64_t{1} << (bit % 64);
}

bool valueSigned(__vpiHandle *handle, const talos_rt_design_info_v1 &objectInfo,
                 PLI_INT32 type, bool hasSemanticCursor,
                 talos_rt_design_cursor_v1 semanticCursor) {
  if (type == vpiNetBit || type == vpiRegBit || type == vpiBitSelect ||
      type == vpiPartSelect || type == vpiIndexedPartSelect)
    return false;
  if (hasSemanticCursor) {
    talos_rt_design_semantic_type_info_v1 info{};
    if (talos_rt_cached_design_semantic_type_info(
            handle->owner->context, semanticCursor, &info) == TALOS_RT_OK)
      return (info.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0;
  }
  if (objectInfo.type_offset != 0) {
    talos_rt_design_type_info_v1 typeInfo{};
    if (talos_rt_cached_design_type_info(handle->owner->context,
                                         {objectInfo.type_offset},
                                         &typeInfo) == TALOS_RT_OK)
      return (typeInfo.flags & TALOS_RT_DESIGN_TYPE_SIGNED) != 0;
  }
  // Legacy immutable records may lack both semantic and physical type
  // metadata. The predefined integer kinds are signed unless explicitly
  // declared otherwise, which current records preserve in one of those two
  // metadata graphs.
  switch (type) {
  case vpiIntegerNet:
  case vpiByteNet:
  case vpiShortIntNet:
  case vpiIntNet:
  case vpiLongIntNet:
  case vpiIntegerVar:
  case vpiByteVar:
  case vpiShortIntVar:
  case vpiIntVar:
  case vpiLongIntVar:
    return true;
  default:
    return false;
  }
}

bool valueSigned(__vpiHandle *handle,
                 const talos_rt_design_info_v1 &objectInfo) {
  talos_rt_design_cursor_v1 semanticCursor{};
  const bool hasSemanticCursor = semanticCursorFor(handle, semanticCursor);
  return valueSigned(handle, objectInfo, vpiTypeForHandle(handle),
                     hasSemanticCursor, semanticCursor);
}

bool valueSigned(__vpiHandle *handle, const VPIValueSource &source) {
  return valueSigned(handle, source.info,
                     static_cast<PLI_INT32>(source.exactType),
                     source.hasSemanticCursor, source.semanticCursor);
}

bool hasUnknownBits(const std::vector<uint64_t> &unknown, uint64_t width) {
  const size_t fullWords = static_cast<size_t>(width / 64);
  for (size_t word = 0; word != fullWords; ++word)
    if (unknown[word] != 0)
      return true;
  const unsigned tail = static_cast<unsigned>(width % 64);
  return tail != 0 && (unknown[fullWords] & ((uint64_t{1} << tail) - 1)) != 0;
}

bool formatRadixValue(std::string &result, const std::vector<uint64_t> &value,
                      const std::vector<uint64_t> &unknown, uint64_t width,
                      unsigned digitBits) {
  static constexpr char digits[] = "0123456789abcdef";
  size_t count = 0;
  if (width != 0 && !checkedWordCount(width, digitBits, count))
    return false;
  result.assign(count, '0');
  for (size_t digitIndex = 0; digitIndex != count; ++digitIndex) {
    const uint64_t firstBit = uint64_t{digitIndex} * digitBits;
    const unsigned bits =
        static_cast<unsigned>(std::min<uint64_t>(digitBits, width - firstBit));
    unsigned digit = 0;
    bool anyUnknown = false;
    bool allUnknown = true;
    bool anyX = false;
    bool anyZ = false;
    for (unsigned bit = 0; bit != bits; ++bit) {
      const uint64_t absolute = firstBit + bit;
      const bool v = logicBit(value, absolute);
      const bool u = logicBit(unknown, absolute);
      if (!u) {
        allUnknown = false;
        digit |= static_cast<unsigned>(v) << bit;
      } else {
        anyUnknown = true;
        anyX |= !v;
        anyZ |= v;
      }
    }
    char rendered = digits[digit];
    if (anyUnknown) {
      if (allUnknown && anyX && !anyZ)
        rendered = 'x';
      else if (allUnknown && anyZ && !anyX)
        rendered = 'z';
      else if (anyX)
        rendered = 'X';
      else
        rendered = 'Z';
    }
    result[count - 1 - digitIndex] = rendered;
  }
  return true;
}

void maskValueWidth(std::vector<uint64_t> &value, uint64_t width) {
  const unsigned tail = static_cast<unsigned>(width % 64);
  if (tail != 0)
    value.back() &= (uint64_t{1} << tail) - 1;
}

void negateWidth(std::vector<uint64_t> &value, uint64_t width) {
  for (uint64_t &word : value)
    word = ~word;
  uint64_t carry = 1;
  for (uint64_t &word : value) {
    const uint64_t previous = word;
    word += carry;
    carry = carry && word < previous;
  }
  maskValueWidth(value, width);
}

void formatDecimalValue(std::string &result,
                        const std::vector<uint64_t> &source,
                        const std::vector<uint64_t> &unknown, uint64_t width,
                        bool isSigned) {
  if (hasUnknownBits(unknown, width)) {
    result = "x";
    return;
  }
  std::vector<uint64_t> magnitude = source;
  maskValueWidth(magnitude, width);
  const bool negative = isSigned && logicBit(magnitude, width - 1);
  if (negative)
    negateWidth(magnitude, width);
  size_t last = magnitude.size();
  while (last != 0 && magnitude[last - 1] == 0)
    --last;
  if (last == 0) {
    result = "0";
    return;
  }
  result.clear();
  while (last != 0) {
    uint64_t remainder = 0;
    for (size_t word = last; word-- != 0;) {
      const unsigned __int128 dividend =
          (static_cast<unsigned __int128>(remainder) << 64) | magnitude[word];
      magnitude[word] = static_cast<uint64_t>(dividend / 10);
      remainder = static_cast<uint64_t>(dividend % 10);
    }
    result.push_back(static_cast<char>('0' + remainder));
    while (last != 0 && magnitude[last - 1] == 0)
      --last;
  }
  if (negative)
    result.push_back('-');
  std::reverse(result.begin(), result.end());
}

long double logicToReal(const std::vector<uint64_t> &value,
                        const std::vector<uint64_t> &unknown, uint64_t width,
                        bool isSigned) {
  std::vector<uint64_t> magnitude = value;
  for (size_t word = 0; word != magnitude.size(); ++word)
    magnitude[word] &= ~unknown[word];
  const bool negative =
      isSigned && logicBit(value, width - 1) && !logicBit(unknown, width - 1);
  if (negative)
    negateWidth(magnitude, width);
  // Convert a single word directly so platforms where long double is double
  // do not round after each bit before rounding the final integer (6.12.1).
  if (width <= 64) {
    long double result = static_cast<long double>(magnitude[0]);
    return negative ? -result : result;
  }
  long double result = 0;
  for (uint64_t bit = width; bit-- != 0;)
    result = std::ldexp(result, 1) + (logicBit(magnitude, bit) ? 1 : 0);
  return negative ? -result : result;
}

// The rightmost character supplies the low eight bits (IEEE 1800-2023
// 6.16, lrm-2023.txt:6721-6727). The destination has been zero-initialized.
void packStringBits(std::string_view bytes, uint64_t width,
                    std::vector<uint64_t> &value) {
  constexpr unsigned characterBits = 8;
  const uint64_t count = std::min<uint64_t>(
      bytes.size(), width / characterBits + (width % characterBits != 0));
  for (uint64_t byte = 0; byte < count; ++byte) {
    const uint64_t bit = byte * characterBits;
    const auto character = static_cast<uint8_t>(bytes[bytes.size() - 1 - byte]);
    value[bit / 64] |= uint64_t{character} << (bit % 64);
  }
  maskValueWidth(value, width);
}

bool packStringValue(std::string_view bytes, std::vector<uint64_t> &value,
                     std::vector<uint64_t> &unknown, uint64_t &width) {
  if (static_cast<uint64_t>(bytes.size()) > UINT64_MAX / 8)
    return false;
  width = static_cast<uint64_t>(bytes.size()) * 8;
  size_t words = 0;
  if (width != 0 && !checkedWordCount(width, 64, words))
    return false;
  value.assign(words, 0);
  unknown.assign(words, 0);
  packStringBits(bytes, width, value);
  return true;
}

PLI_INT32 strengthCode(unsigned distance) {
  static constexpr PLI_INT32 codes[] = {
      vpiHiZ,         vpiSmallCharge, vpiMediumCharge, vpiWeakDrive,
      vpiLargeCharge, vpiPullDrive,   vpiStrongDrive,  vpiSupplyDrive,
  };
  return codes[std::min<unsigned>(distance, 7)];
}

void decodeStrengthRange(uint16_t range, PLI_INT32 &strength0,
                         PLI_INT32 &strength1) {
  if (range == 0) {
    strength0 = vpiStrongDrive;
    strength1 = vpiStrongDrive;
    return;
  }
  unsigned low = 0;
  while (low != 15 && (range & (uint16_t{1} << low)) == 0)
    ++low;
  unsigned high = 15;
  while (high != low && (range & (uint16_t{1} << (high - 1))) == 0)
    --high;
  --high;
  strength0 = strengthCode(low <= 7 ? 7 - low : low - 7);
  strength1 = strengthCode(high <= 7 ? 7 - high : high - 7);
}

bool useDirectStateForValue(const talos_rt_context *context) {
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  return plan && !context->vpiObservationDemand &&
         (plan->flags & TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE) != 0 &&
         !context->nativeScheduleDeoptimized && context->execution &&
         plan->state_bit_count == context->execution->state_bit_count &&
         plan->state_value && plan->state_unknown;
}

bool readNetStrength(__vpiHandle *handle, talos_rt_design_cursor_v1 cursor,
                     uint64_t bitOffset, uint16_t &range) {
  uint64_t stateOffset = 0;
  if (talos_rt_design_state_offset(handle->owner->context, cursor, bitOffset,
                                   &stateOffset) != TALOS_RT_OK) {
    setError(handle->owner, "VPI net strength offset is unavailable",
             vpiInternal);
    return false;
  }
  const bool useDirectState = useDirectStateForValue(handle->owner->context);
  if (talos_rt_design_net_strength(handle->owner->context, stateOffset, &range,
                                   useDirectState) == TALOS_RT_OK)
    return true;
  setError(handle->owner, "could not retrieve VPI net strength", vpiInternal);
  return false;
}

struct VPISelectedSpan {
  talos_rt_design_cursor_v1 cursor{};
  talos_rt_design_info_v1 info{};
  uint32_t exactType = 0;
  uint64_t offset = 0;
  uint64_t width = 0;
};

bool readKnownExpressionInteger(__vpiHandle *expression, int64_t &result) {
  const auto *policy = valuePolicyFor(expression);
  VPIValueSource source{};
  std::vector<uint64_t> value, unknown;
  return policy && valueSourceFor(expression, *policy, source) &&
         valueRequirementsSatisfied(expression, source, *policy) &&
         readValue(expression, source, value, unknown) &&
         knownExpressionInteger(expression, source.semanticCursor,
                                source.info.bit_width, value, unknown, result);
}

// Resolve source selections to their current underlying declaration and span.
// Strength forwarding alone may look through scalar concat/replication. Those
// Operation occurrences never become aliases for object comparison (38.3).
talos_rt_status selectedObjectSpan(__vpiHandle *handle,
                                   const VPIValueSource &initial,
                                   uint64_t width, bool forwardScalarConcat,
                                   VPISelectedSpan &span) {
  auto *context = handle->owner->context;
  __vpiHandle selected;
  selected.owner = handle->owner;
  selected.cursor = handle->cursor;
  selected.exactVpiType = handle->exactVpiType;
  selected.frameActivation = handle->frameActivation;
  selected.expressionFrameActivation = handle->expressionFrameActivation;
  selected.dynamicObject = handle->dynamicObject;
  selected.dynamicIdentity = handle->dynamicIdentity;
  VPIValueSource source = initial;
  uint64_t offset = 0;
  auto operand = [&](uint32_t index, __vpiHandle &child) {
    child.owner = handle->owner;
    child.expressionFrameActivation = handle->expressionFrameActivation;
    child.dynamicObject = handle->dynamicObject;
    child.dynamicIdentity = handle->dynamicIdentity;
    if (talos_rt_cached_vpi_expression_operand(
            context, selected.cursor, index, &child.cursor,
            &child.exactVpiType) != TALOS_RT_OK)
      return false;
    inheritExpressionContext(child, selected);
    return true;
  };
  auto integer = [&](uint32_t index, int64_t &result) {
    __vpiHandle child;
    return operand(index, child) && readKnownExpressionInteger(&child, result);
  };
  for (;;) {
    VPIExpressionInfo expression{};
    if (talos_rt_cached_vpi_expression(context, selected.cursor, &expression) !=
        TALOS_RT_OK) {
      uint64_t base =
          source.form == VPIObjectForm::Indexed ? source.selectionBitOffset : 0;
      if (!width || offset > source.info.bit_width ||
          width > source.info.bit_width - offset || offset > UINT64_MAX - base)
        return TALOS_RT_EOF;
      span = {source.cursor, source.info, source.exactType, base + offset,
              width};
      return TALOS_RT_OK;
    }
    // A one-bit concatenation can contain exactly one positive-width data
    // operand. Preserve its structural net connection, including {1{net}}.
    if (forwardScalarConcat && expression.kind == vpiOperation &&
        expression.bitWidth == 1) {
      bool concat =
          expression.code == vpiConcatOp && expression.operandCount == 1;
      int64_t repetitions = 0;
      bool repeat = expression.code == vpiMultiConcatOp &&
                    expression.operandCount == 2 && integer(0, repetitions) &&
                    repetitions == 1;
      if (concat || repeat) {
        __vpiHandle child;
        if (!operand(repeat ? 1 : 0, child))
          return TALOS_RT_INVALID_DESIGN;
        const auto *policy = valuePolicyFor(&child);
        if (!policy || !valueSourceFor(&child, *policy, source))
          return TALOS_RT_INVALID_HANDLE;
        selected.cursor = child.cursor;
        selected.exactVpiType = child.exactVpiType;
        continue;
      }
    }
    if (!talos::reflection::isVPIBitSelection(expression.kind) &&
        expression.kind != vpiPartSelect &&
        expression.kind != vpiIndexedPartSelect)
      return TALOS_RT_EOF;
    __vpiHandle parent;
    if (!operand(0, parent))
      return TALOS_RT_INVALID_DESIGN;
    const auto *policy = valuePolicyFor(&parent);
    VPIValueSource parentSource{};
    talos_rt_design_semantic_type_info_v1 semantic{};
    if (!policy || !valueSourceFor(&parent, *policy, parentSource) ||
        talos_rt_cached_design_semantic_type_info(
            context, parentSource.semanticCursor, &semantic) != TALOS_RT_OK)
      return TALOS_RT_INVALID_DESIGN;
    bool indexed = expression.kind == vpiIndexedPartSelect;
    bool hasRange = (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0;
    bool ascending = hasRange && semantic.range_left < semantic.range_right;
    int64_t right = hasRange ? semantic.range_right : 0;
    int64_t bound = 0;
    if (!integer(indexed ||
                         talos::reflection::isVPIBitSelection(expression.kind)
                     ? 1
                     : 2,
                 bound))
      return handle->owner->errorLevel ? TALOS_RT_INVALID_HANDLE : TALOS_RT_EOF;
    __int128 first = bound;
    if (indexed && expression.code == 1 && ascending)
      first += expression.bitWidth - 1;
    if (indexed && expression.code == 2 && !ascending)
      first -= expression.bitWidth - 1;
    __int128 index = ascending ? first - offset : first + offset;
    __int128 parentOffset = ascending ? static_cast<__int128>(right) - index
                                      : index - static_cast<__int128>(right);
    if (parentOffset < 0 || parentOffset > parentSource.info.bit_width ||
        width >
            parentSource.info.bit_width - static_cast<uint64_t>(parentOffset))
      return TALOS_RT_EOF;
    offset = static_cast<uint64_t>(parentOffset);
    selected.cursor = parent.cursor;
    selected.exactVpiType = parent.exactVpiType;
    source = parentSource;
  }
}

// Pure selections preserve the underlying net bit's resolved strength. Other
// expressions have ordinary value strength; they are not aliases to a net.
talos_rt_status readSelectedNetStrength(__vpiHandle *handle,
                                        const VPIValueSource &initial,
                                        uint16_t &strength) {
  VPISelectedSpan span{};
  auto status = selectedObjectSpan(handle, initial, 1, true, span);
  if (status != TALOS_RT_OK)
    return status;
  if (span.info.kind != TALOS_RT_DESIGN_RECORD_NET)
    return TALOS_RT_EOF;
  return readNetStrength(handle, span.cursor, span.offset, strength)
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_HANDLE;
}

bool isSourceSelection(__vpiHandle *handle, VPIExpressionInfo *out = nullptr) {
  if (handle->form != VPIObjectForm::Design || handle->statement)
    return false;
  VPIExpressionInfo expression{};
  if (talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                     &expression) != TALOS_RT_OK ||
      !(talos::reflection::isVPIBitSelection(expression.kind) ||
        expression.kind == vpiPartSelect ||
        expression.kind == vpiIndexedPartSelect))
    return false;
  if (out)
    *out = expression;
  return true;
}

struct VPISelectedObjectIdentity {
  uint32_t domain = 0;
  uint64_t backing = 0, offset = 0, width = 0;
  bool operator==(const VPISelectedObjectIdentity &other) const {
    return domain == other.domain && backing == other.backing &&
           offset == other.offset && width == other.width;
  }
};

bool selectedObjectIdentity(__vpiHandle *handle,
                            VPISelectedObjectIdentity &identity) {
  if (handle->form != VPIObjectForm::Design &&
      handle->form != VPIObjectForm::Indexed)
    return false;
  const auto *policy = valuePolicyFor(handle);
  VPIValueSource source{};
  VPISelectedSpan span{};
  if (!policy || !valueSourceFor(handle, *policy, source) ||
      selectedObjectSpan(handle, source, source.info.bit_width, false, span) !=
          TALOS_RT_OK)
    return false;
  // Physical state and immutable declarations occupy separate identity
  // domains. Equal parameter values never identify different declarations.
  if (span.info.kind == TALOS_RT_DESIGN_RECORD_STORAGE ||
      span.info.kind == TALOS_RT_DESIGN_RECORD_NET) {
    uint64_t stateOffset = 0;
    if (talos_rt_design_state_offset(handle->owner->context, span.cursor,
                                     span.offset, &stateOffset) != TALOS_RT_OK)
      return false;
    identity = {span.info.kind, 0, stateOffset, span.width};
    return true;
  }
  if (span.exactType == vpiParameter || span.exactType == vpiSpecParam) {
    identity = {TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, span.cursor.offset,
                span.offset, span.width};
    return true;
  }
  if (span.info.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL) {
    // Source selections keep their occurrence after return, but 38.3 requires
    // a currently existing actual. Resolve the declaration in this invocation
    // before comparing allocation identity, including aliases to automatics.
    __vpiHandle actual;
    actual.owner = handle->owner;
    actual.cursor = span.cursor;
    inheritExpressionContext(actual, *handle);
    auto frame = handle->owner->frames.find(actual.frameActivation);
    if (!actual.localDeclarationID || frame == handle->owner->frames.end())
      return false;
    auto bound = frame->second.localReferences.find(actual.localDeclarationID);
    talos_rt_design_info_v1 declaration{};
    if (bound == frame->second.localReferences.end() ||
        talos_rt_cached_design_info(handle->owner->context, span.cursor,
                                    &declaration) != TALOS_RT_OK ||
        readFrameReference(handle->owner, bound->second, span.cursor,
                           declaration, span.offset, span.width, nullptr,
                           nullptr) != TALOS_RT_OK)
      return false;
    talos_rt_stable_handle_v1 decoded{};
    if (bound->second.kind <= 1 &&
        talos_rt_stable_handle_decode(bound->second.payload, &decoded) &&
        decoded.kind == TALOS_RT_STABLE_HANDLE_AUTOMATIC &&
        decoded.offset >= 0 &&
        span.offset <= UINT64_MAX - uint64_t(decoded.offset)) {
      // Automatic allocation IDs occupy a domain separate from image records
      // and from bit offsets in the persistent design state.
      identity = {UINT32_MAX, decoded.id,
                  uint64_t(decoded.offset) + span.offset, span.width};
      return true;
    }
    setError(handle->owner,
             "selected alias backing identity is not yet available", vpiNotice);
  }
  // Other weak storage requires its exact live backing identity; a recipe
  // cursor alone cannot establish equivalence.
  return false;
}

// 37.58d2: a selected bit/span sees whole-parent uses and overlapping
// selections, not uses confined to unrelated bits. Candidate recipes are
// immutable; their indices are evaluated at this query's observation point.
talos_rt_status selectedUseRanges(__vpiHandle *handle,
                                  std::vector<VPIRelationRange> &ranges) {
  const auto *policy = valuePolicyFor(handle);
  VPIValueSource source{};
  VPISelectedSpan span{};
  if (!policy || !valueSourceFor(handle, *policy, source))
    return TALOS_RT_INVALID_HANDLE;
  auto status =
      selectedObjectSpan(handle, source, source.info.bit_width, false, span);
  if (status != TALOS_RT_OK)
    return status;
  std::vector<VPISelectedUseCandidate> candidates;
  status = talos_rt_cached_vpi_selected_use_candidates(
      handle->owner->context, span.cursor, source.exactType, candidates);
  if (status != TALOS_RT_OK)
    return status;
  std::unordered_set<uint64_t> seen;
  const auto *edge = talos::reflection::findVPITraversal(
      source.exactType, vpiUse, talos::reflection::VPITraversalMode::Iterate);
  if (!edge)
    return TALOS_RT_EOF;
  for (const auto &candidate : candidates) {
    if (candidate.selection.offset) {
      __vpiHandle selected;
      selected.owner = handle->owner;
      selected.cursor = candidate.selection;
      if (talos_rt_cached_vpi_type(handle->owner->context, selected.cursor,
                                   &selected.exactVpiType) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
      inheritExpressionContext(selected, *handle);
      const auto *candidatePolicy = valuePolicyFor(&selected);
      VPIValueSource candidateSource{};
      VPISelectedSpan candidateSpan{};
      if (!candidatePolicy ||
          !valueSourceFor(&selected, *candidatePolicy, candidateSource))
        return TALOS_RT_INVALID_HANDLE;
      status = selectedObjectSpan(&selected, candidateSource,
                                  candidateSource.info.bit_width, false,
                                  candidateSpan);
      if (status == TALOS_RT_EOF)
        continue;
      if (status != TALOS_RT_OK)
        return status;
      if (candidateSpan.cursor.offset != span.cursor.offset ||
          candidateSpan.offset >= span.offset + span.width ||
          span.offset >= candidateSpan.offset + candidateSpan.width)
        continue;
    }
    for (uint64_t index = 0; index != candidate.owners.count; ++index) {
      talos_rt_design_cursor_v1 owner{};
      uint32_t kind = 0;
      bool statement = false;
      uint64_t token = candidate.owners.first + index;
      if (talos_rt_cached_vpi_relation_target(handle->owner->context, token,
                                              &owner, &kind,
                                              &statement) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
      if (talos::reflection::vpiObjectSetContains(edge->targets, kind) &&
          seen.insert(owner.offset).second)
        ranges.push_back({token, 1});
    }
  }
  return ranges.empty() ? TALOS_RT_EOF : TALOS_RT_OK;
}

struct VPINetConnectionRead {
  VPINetConnectionCandidate candidate;
  bool direct = true;
  uint64_t resultOffset = 0;
  uint64_t visibleWidth = UINT64_MAX;
};

// Preserve source dependencies without inferring Boolean influence. Only
// concatenation/replication transports exact result-bit offsets; an ordinary
// operator or an address read names the whole containing loading object.
talos_rt_status expandNetConnectionReads(
    __vpiHandle *handle, const VPINetConnectionCandidate &candidate,
    bool bitQuery, std::vector<VPINetConnectionRead> &reads) {
  auto *context = handle->owner->context;
  auto width = [&](talos_rt_design_cursor_v1 cursor, uint64_t &result) {
    VPIExpressionInfo recipe{};
    if (talos_rt_cached_vpi_expression(context, cursor, &recipe) ==
        TALOS_RT_OK) {
      result = recipe.bitWidth;
      return !recipe.sourceOnly && result;
    }
    // Width planning is immutable metadata inspection. Unrelated unbound
    // declarations/calls must not trigger value notices or require live state.
    talos_rt_design_info_v1 info{};
    if (talos_rt_cached_design_info(context, cursor, &info) != TALOS_RT_OK)
      return false;
    result = info.bit_width;
    return result != 0;
  };
  struct Pending {
    talos_rt_design_cursor_v1 cursor{};
    uint32_t kind = 0;
    bool addressOnly = false, direct = false;
    uint64_t offset = 0, visible = UINT64_MAX;
  };
  Pending root{candidate.expression,
               candidate.expressionKind,
               candidate.addressOnly,
               false,
               0,
               UINT64_MAX};
  uint64_t expressionWidth = 0, assignmentWidth = 0;
  if (!root.addressOnly && width(root.cursor, expressionWidth)) {
    VPIExpressionInfo recipe{};
    bool concatenation =
        talos_rt_cached_vpi_expression(context, root.cursor, &recipe) ==
            TALOS_RT_OK &&
        recipe.kind == vpiOperation &&
        (recipe.code == vpiConcatOp || recipe.code == vpiMultiConcatOp);
    if (candidate.ownerKind == vpiPrimTerm) {
      root.direct = true;
      root.visible = 1; // Primitive input expressions use their scalar result.
    } else if (candidate.peer.offset &&
               width(candidate.peer, assignmentWidth) &&
               (assignmentWidth <= expressionWidth || concatenation)) {
      root.direct = true;
      root.visible = std::min(assignmentWidth, expressionWidth);
    }
  }
  std::vector<Pending> pending{root};
  while (!pending.empty()) {
    Pending current = pending.back();
    pending.pop_back();
    VPIExpressionInfo recipe{};
    auto status =
        talos_rt_cached_vpi_expression(context, current.cursor, &recipe);
    if (status != TALOS_RT_OK && status != TALOS_RT_EOF)
      return status;
    auto operand = [&](uint32_t index, Pending &child) {
      child = current;
      return talos_rt_cached_vpi_expression_operand(
          context, current.cursor, index, &child.cursor, &child.kind);
    };
    const bool selection =
        status == TALOS_RT_OK &&
        (recipe.kind == vpiPartSelect || recipe.kind == vpiIndexedPartSelect ||
         talos::reflection::isVPIBitSelection(recipe.kind));
    if (selection) {
      // Address reads do not depend on the validity of the selected data span.
      for (uint32_t index = 0; index != recipe.operandCount; ++index) {
        Pending child;
        if (operand(index, child) != TALOS_RT_OK)
          return TALOS_RT_INVALID_DESIGN;
        child.addressOnly = index == 0;
        child.direct = false;
        child.offset = 0;
        child.visible = UINT64_MAX;
        pending.push_back(child);
      }
      if (current.addressOnly)
        continue;
    } else if (status == TALOS_RT_OK && recipe.kind == vpiOperation) {
      bool concat = recipe.code == vpiConcatOp;
      bool repeat = recipe.code == vpiMultiConcatOp;
      if (current.addressOnly || !current.direct || recipe.sourceOnly ||
          (!concat && !repeat)) {
        for (uint32_t index = 0; index != recipe.operandCount; ++index) {
          Pending child;
          if (operand(index, child) != TALOS_RT_OK)
            return TALOS_RT_INVALID_DESIGN;
          child.direct = false;
          child.offset = 0;
          child.visible = UINT64_MAX;
          pending.push_back(child);
        }
        continue;
      }
      std::vector<std::pair<Pending, uint64_t>> data;
      uint64_t blockWidth = 0;
      for (uint32_t index = repeat ? 1 : 0; index != recipe.operandCount;
           ++index) {
        Pending child;
        uint64_t childWidth = 0;
        if (operand(index, child) != TALOS_RT_OK ||
            !width(child.cursor, childWidth) ||
            childWidth > UINT64_MAX - blockWidth)
          return TALOS_RT_INVALID_DESIGN;
        blockWidth += childWidth;
        data.push_back({child, childWidth});
      }
      if (!blockWidth || !recipe.bitWidth ||
          recipe.bitWidth % blockWidth != 0 ||
          (!repeat && recipe.bitWidth != blockWidth))
        return TALOS_RT_INVALID_DESIGN;
      uint64_t repetitions = repeat ? recipe.bitWidth / blockWidth : 1;
      // Vector queries return the same source occurrence once. The low copy
      // already covers every visible part of an operand in all later copies.
      if (!bitQuery)
        repetitions = 1;
      for (uint64_t repetition = 0; repetition != repetitions; ++repetition) {
        uint64_t offset = repetition * blockWidth;
        if (offset >= current.visible)
          break;
        for (auto child = data.rbegin(); child != data.rend(); ++child) {
          Pending next = child->first;
          if (offset >= current.visible) {
            // Clipping removes the data connection, not source addressing
            // reads within that expression. Later copies share these reads.
            next.addressOnly = true;
            next.direct = false;
            next.offset = 0;
            next.visible = UINT64_MAX;
          } else {
            if (offset > UINT64_MAX - current.offset)
              return TALOS_RT_INVALID_DESIGN;
            next.offset = current.offset + offset;
            next.visible = std::min(child->second, current.visible - offset);
          }
          pending.push_back(next);
          offset += child->second;
        }
      }
      continue;
    } else if (current.addressOnly) {
      continue;
    }
    if (current.kind != vpiNet && current.kind != vpiBitNet &&
        current.kind != vpiNetBit && current.kind != vpiPartSelect &&
        current.kind != vpiIndexedPartSelect)
      continue;
    VPINetConnectionRead read{candidate, current.direct, current.offset,
                              current.visible};
    read.candidate.expression = current.cursor;
    read.candidate.expressionKind = current.kind;
    reads.push_back(read);
  }
  return TALOS_RT_OK;
}

// 37.16d18/d19: derive connectivity from exact retained source roles and
// snapshot the selected simulation span at iterator construction.
talos_rt_status
selectedNetConnections(__vpiHandle *handle, uint32_t selector,
                       std::vector<VPIConnectionTarget> &targets) {
  const bool drivers = selector == vpiDriver || selector == vpiLocalDriver;
  const bool local = selector == vpiLocalDriver || selector == vpiLocalLoad;
  auto *context = handle->owner->context;
  const auto *policy = valuePolicyFor(handle);
  VPIValueSource source{};
  VPISelectedSpan query{};
  if (!policy || !valueSourceFor(handle, *policy, source))
    return TALOS_RT_INVALID_HANDLE;
  auto status =
      selectedObjectSpan(handle, source, source.info.bit_width, false, query);
  if (status != TALOS_RT_OK)
    return status;
  if (query.info.kind != TALOS_RT_DESIGN_RECORD_NET)
    return TALOS_RT_EOF;
  talos_rt_design_info_v1 declaration{};
  if (talos_rt_cached_design_info(context, query.cursor, &declaration) !=
      TALOS_RT_OK)
    return TALOS_RT_INVALID_DESIGN;
  const bool bitQuery = source.exactType == vpiNetBit;
  VPIFixedPropertyValue netType{};
  if (drivers && bitQuery &&
      talos_rt_cached_vpi_fixed_property(context, query.cursor, vpiNetType,
                                         &netType) == TALOS_RT_OK &&
      (netType.payload == vpiNettypeNet ||
       netType.payload == vpiNettypeNetSelect))
    return TALOS_RT_EOF;
  uint64_t queryOffset = 0;
  if (talos_rt_design_state_offset(context, query.cursor, query.offset,
                                   &queryOffset) != TALOS_RT_OK)
    return TALOS_RT_INVALID_DESIGN;
  talos_rt_design_cursor_v1 queryModule = query.cursor;
  if (local) {
    uint32_t kind = 0;
    for (;;) {
      if (talos_rt_cached_vpi_type(context, queryModule, &kind) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
      if (kind == vpiModule)
        break;
      if (kind == vpiInterface || kind == vpiProgram ||
          talos_rt_cached_design_parent(context, queryModule, &queryModule) !=
              TALOS_RT_OK) {
        queryModule = {};
        break;
      }
    }
  }
  const auto *edge = talos::reflection::findVPITraversal(
      source.exactType, selector, talos::reflection::VPITraversalMode::Iterate);
  if (!edge)
    return TALOS_RT_EOF;
  auto append = [&](VPIConnectionTarget target) {
    if (!talos::reflection::vpiObjectSetContains(edge->targets, target.kind))
      return;
    // An indivisible read represents the whole assignment. Its bit objects
    // would duplicate that loading occurrence; concat-only offsets stay exact.
    if (bitQuery && target.kind == vpiContAssign)
      targets.erase(std::remove_if(targets.begin(), targets.end(),
                                   [&](const auto &other) {
                                     return other.cursor.offset ==
                                                target.cursor.offset &&
                                            other.kind == vpiContAssignBit;
                                   }),
                    targets.end());
    if (bitQuery && target.kind == vpiContAssignBit &&
        std::any_of(targets.begin(), targets.end(), [&](const auto &other) {
          return other.cursor.offset == target.cursor.offset &&
                 other.kind == vpiContAssign;
        }))
      return;
    if (std::none_of(targets.begin(), targets.end(), [&](const auto &other) {
          return target.cursor.offset == other.cursor.offset &&
                 target.kind == other.kind &&
                 target.assignmentOffset == other.assignmentOffset;
        }))
      targets.push_back(target);
  };
  // Interface/program local connectivity keeps its existing exact physical
  // rows. Do not merge their instances through an enclosing module.
  if (local && !queryModule.offset) {
    VPIRelationRange physical{};
    status = talos_rt_cached_vpi_relation_range(context, query.cursor, selector,
                                                true, &physical);
    if (status != TALOS_RT_OK)
      return status;
    for (uint64_t index = 0; index != physical.count; ++index) {
      VPIConnectionTarget target;
      if (talos_rt_cached_vpi_relation_target(context, physical.first + index,
                                              &target.cursor, &target.kind,
                                              &target.statement) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
      append(target);
    }
    return targets.empty() ? TALOS_RT_EOF : TALOS_RT_OK;
  }
  std::vector<VPINetConnectionCandidate> candidates;
  status = talos_rt_cached_vpi_net_connection_candidates(context, drivers,
                                                         candidates);
  if (status != TALOS_RT_OK && status != TALOS_RT_EOF)
    return status;
  std::vector<VPINetConnectionRead> reads;
  for (const auto &candidate : candidates) {
    if (local && candidate.module.offset != queryModule.offset)
      continue;
    if (drivers)
      reads.push_back({candidate, true, 0, UINT64_MAX});
    else {
      status = expandNetConnectionReads(handle, candidate, bitQuery, reads);
      if (status != TALOS_RT_OK)
        return status;
    }
  }
  std::unordered_set<uint64_t> derivedOwners;
  for (const auto &read : reads) {
    const auto &candidate = read.candidate;
    __vpiHandle expression;
    expression.owner = handle->owner;
    expression.cursor = candidate.expression;
    expression.exactVpiType = candidate.expressionKind;
    inheritExpressionContext(expression, *handle);
    const auto *expressionPolicy = valuePolicyFor(&expression);
    VPIValueSource actual{};
    VPISelectedSpan span{};
    // Every flattened data read has an exact declaration/select endpoint.
    if (candidate.expressionKind != vpiNet &&
        candidate.expressionKind != vpiBitNet &&
        candidate.expressionKind != vpiNetBit &&
        candidate.expressionKind != vpiPartSelect &&
        candidate.expressionKind != vpiIndexedPartSelect)
      continue;
    // Ignore unrelated declarations before evaluating any live index. A
    // selection elsewhere in the design need not have a readable index in
    // this activation. This structural pass does not infer a selected span.
    auto backing = candidate.expression;
    for (;;) {
      VPIExpressionInfo recipe{};
      if (talos_rt_cached_vpi_expression(context, backing, &recipe) !=
          TALOS_RT_OK)
        break;
      if (recipe.kind != vpiPartSelect && recipe.kind != vpiIndexedPartSelect &&
          !talos::reflection::isVPIBitSelection(recipe.kind)) {
        backing = {};
        break;
      }
      uint32_t kind = 0;
      if (talos_rt_cached_vpi_expression_operand(context, backing, 0, &backing,
                                                 &kind) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
    }
    talos_rt_design_info_v1 backingInfo{};
    uint64_t backingOffset = 0;
    if (!backing.offset ||
        talos_rt_cached_design_info(context, backing, &backingInfo) !=
            TALOS_RT_OK ||
        backingInfo.kind != TALOS_RT_DESIGN_RECORD_NET)
      continue;
    if (talos_rt_design_state_offset(context, backing, 0, &backingOffset) !=
        TALOS_RT_OK)
      return TALOS_RT_INVALID_DESIGN;
    if (backingOffset >= queryOffset + query.width ||
        queryOffset >= backingOffset + backingInfo.bit_width)
      continue;
    if (!expressionPolicy ||
        !valueSourceFor(&expression, *expressionPolicy, actual))
      return TALOS_RT_INVALID_HANDLE;
    status = selectedObjectSpan(&expression, actual, actual.info.bit_width,
                                false, span);
    if (status == TALOS_RT_EOF)
      continue;
    if (status != TALOS_RT_OK)
      return status;
    if (span.info.kind != TALOS_RT_DESIGN_RECORD_NET)
      continue;
    span.width = std::min(span.width, read.visibleWidth);
    if (!span.width)
      continue;
    uint64_t first = 0;
    if (talos_rt_design_state_offset(context, span.cursor, span.offset,
                                     &first) != TALOS_RT_OK)
      return TALOS_RT_INVALID_DESIGN;
    if (first >= queryOffset + query.width || queryOffset >= first + span.width)
      continue;
    derivedOwners.insert(candidate.owner.offset);
    if (candidate.ownerKind == vpiPort) {
      append({candidate.owner, vpiPort, false, UINT64_MAX});
      continue;
    }
    if (!bitQuery && query.width > 1 &&
        (candidate.expressionKind == vpiPartSelect ||
         candidate.expressionKind == vpiIndexedPartSelect) &&
        (first != queryOffset || span.width != query.width)) {
      append(
          {candidate.expression, candidate.expressionKind, false, UINT64_MAX});
      continue;
    }
    if (candidate.ownerKind == vpiPrimTerm) {
      // Inputs have a scalar result boundary; indivisible input operations
      // retain all their real operand reads without inventing a bit map.
      if (!drivers || span.width == 1)
        append({candidate.owner, vpiPrimTerm, false, UINT64_MAX});
      continue;
    }
    if (bitQuery && (drivers || read.direct)) {
      uint64_t offset = queryOffset - first;
      if (offset > UINT64_MAX - read.resultOffset)
        return TALOS_RT_INVALID_DESIGN;
      append({candidate.owner, vpiContAssignBit, true,
              read.resultOffset + offset});
    } else {
      append({candidate.owner, vpiContAssign, true, UINT64_MAX});
    }
  }
  // Preserve other retained connection families. Direct assignments and
  // terminals above are re-derived, including collapsed backing aliases.
  VPIRelationRange physical{};
  status = talos_rt_cached_vpi_relation_range(context, query.cursor, selector,
                                              true, &physical);
  if (status != TALOS_RT_OK && status != TALOS_RT_EOF)
    return status;
  if (status == TALOS_RT_OK)
    for (uint64_t index = 0; index != physical.count; ++index) {
      VPIConnectionTarget target;
      if (talos_rt_cached_vpi_relation_target(context, physical.first + index,
                                              &target.cursor, &target.kind,
                                              &target.statement) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
      if ((target.kind == vpiContAssign || target.kind == vpiPrimTerm) &&
          (bitQuery || derivedOwners.count(target.cursor.offset)))
        continue;
      // Other whole-vector relations have no selected-bit transport proof.
      if (!bitQuery || declaration.bit_width == 1)
        append(target);
    }
  return targets.empty() ? TALOS_RT_EOF : TALOS_RT_OK;
}

bool preparePrimitiveValue(__vpiHandle *handle, VPIValueSource &source) {
  auto *context = handle->owner->context;
  auto unavailable = [&]() {
    setError(handle->owner, "primitive value has no exact retained source",
             vpiNotice);
    return false;
  };
  auto direction = [&](talos_rt_design_cursor_v1 terminal) -> uint32_t {
    VPIFixedPropertyValue value{};
    if (talos_rt_cached_vpi_fixed_property(context, terminal, vpiDirection,
                                           &value) != TALOS_RT_OK)
      return 0;
    return static_cast<uint32_t>(value.payload);
  };
  talos_rt_design_cursor_v1 terminal = source.cursor;
  if (source.exactType != vpiPrimTerm) {
    VPIRelationRange terminals{};
    if (talos_rt_cached_vpi_relation_range(context, source.cursor, vpiPrimTerm,
                                           true, &terminals) != TALOS_RT_OK)
      return unavailable();
    uint32_t outputs = 0;
    for (uint64_t index = 0; index != terminals.count; ++index) {
      talos_rt_design_cursor_v1 candidate{};
      uint32_t kind = 0;
      bool statement = false;
      if (talos_rt_cached_vpi_relation_target(context, terminals.first + index,
                                              &candidate, &kind,
                                              &statement) != TALOS_RT_OK ||
          statement || kind != vpiPrimTerm)
        return unavailable();
      if (direction(candidate) == vpiOutput) {
        terminal = candidate;
        ++outputs;
      }
    }
    // Multiple-output primitives need a publication-equivalence proof: output
    // specify paths can differ even when the primitive truth function is
    // shared.
    if (outputs != 1)
      return unavailable();
  }
  uint16_t strength = 0;
  if (direction(terminal) == vpiOutput) {
    VPITerminalDriverBinding binding{};
    if (talos_rt_cached_vpi_terminal_driver(context, terminal, &binding) !=
            TALOS_RT_OK ||
        talos_rt_design_driver_strength(
            context, binding.lowStateOffset, binding.highStateOffset, &strength,
            useDirectStateForValue(context)) != TALOS_RT_OK)
      return unavailable();
  } else if (source.exactType == vpiPrimTerm &&
             direction(terminal) == vpiInput) {
    VPIRelationRange expressions{};
    __vpiHandle expression;
    expression.owner = handle->owner;
    bool statement = false;
    if (talos_rt_cached_vpi_relation_range(context, terminal, vpiExpr, false,
                                           &expressions) != TALOS_RT_OK ||
        expressions.count != 1 ||
        talos_rt_cached_vpi_relation_target(
            context, expressions.first, &expression.cursor,
            &expression.exactVpiType, &statement) != TALOS_RT_OK ||
        statement)
      return unavailable();
    const auto *policy = valuePolicyFor(&expression);
    VPIValueSource actual{};
    if (!policy || !valueSourceFor(&expression, *policy, actual) ||
        actual.info.bit_width != 1 ||
        !valueRequirementsSatisfied(&expression, actual, *policy))
      return unavailable();
    auto netStrength = readSelectedNetStrength(&expression, actual, strength);
    if (netStrength != TALOS_RT_OK && netStrength != TALOS_RT_EOF)
      return unavailable();
    if (netStrength == TALOS_RT_EOF) {
      std::vector<uint64_t> value, unknown;
      if (!readValue(&expression, actual, value, unknown))
        return false;
      bool v = (value[0] & 1) != 0;
      bool u = (unknown[0] & 1) != 0;
      constexpr uint16_t strong0 = uint16_t{1} << 1;
      constexpr uint16_t strong1 = uint16_t{1} << 13;
      strength = u ? (v ? uint16_t{1} << 7 : strong0 | strong1)
                   : (v ? strong1 : strong0);
    }
  } else {
    return unavailable();
  }
  source.primitiveValue = true;
  source.primitiveStrength = strength;
  source.info.bit_width = 1;
  return true;
}

// IEEE 1800-2023 38.15 Table 38-3 (lrm-2023.txt:71949-71963)
// distinguishes mixed groups with uppercase X/Z on reads. Either case on
// input supplies an X or Z for the whole group, since the individual bits
// of a mixed group cannot be recovered.
bool decodeRadixValue(__vpiHandle *handle, std::string_view text,
                      uint64_t width, unsigned digitBits,
                      std::vector<uint64_t> &value,
                      std::vector<uint64_t> &unknown) {
  uint64_t offset = 0;
  for (auto it = text.rbegin(); it != text.rend(); ++it) {
    const char c = *it;
    if (c == '_')
      continue;
    const bool x = c == 'x' || c == 'X';
    const bool z = c == 'z' || c == 'Z' || (digitBits == 1 && c == '?');
    constexpr unsigned invalidDigit = 16;
    unsigned digit = invalidDigit;
    if (c >= '0' && c <= '9')
      digit = c - '0';
    else if (c >= 'a' && c <= 'f')
      digit = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F')
      digit = c - 'A' + 10;
    if (!x && !z && digit >= (1u << digitBits)) {
      const char *message = digitBits == 1 ? "invalid binary digit in VPI write"
                            : digitBits == 3
                                ? "invalid octal digit in VPI write"
                                : "invalid hexadecimal digit in VPI write";
      setError(handle->owner, message);
      return false;
    }
    // Retain the least significant bits and validate even discarded digits.
    const unsigned bits = std::min<uint64_t>(digitBits, width - offset);
    for (unsigned bit = 0; bit < bits; ++bit) {
      if (z || (!x && (digit & (1u << bit))))
        setLogicBit(value, offset + bit);
      if (x || z)
        setLogicBit(unknown, offset + bit);
    }
    offset += bits;
  }
  return true;
}

// Table 38-3 specifies decimal digits (lrm-2023.txt:71957). Keep the
// low limbs of the unsigned magnitude as each digit is accumulated.
bool decodeDecimalValue(__vpiHandle *handle, std::string_view text,
                        std::vector<uint64_t> &value) {
  bool haveDigit = false;
  for (char digit : text) {
    if (digit == '_')
      continue;
    if (digit < '0' || digit > '9') {
      setError(handle->owner, "invalid decimal digit in VPI write");
      return false;
    }
    haveDigit = true;
    uint64_t carry = digit - '0';
    for (uint64_t &word : value) {
      const unsigned __int128 accumulated =
          static_cast<unsigned __int128>(word) * 10 + carry;
      word = static_cast<uint64_t>(accumulated);
      carry = static_cast<uint64_t>(accumulated >> 64);
    }
  }
  if (!haveDigit)
    setError(handle->owner, "empty decimal value in VPI write");
  return haveDigit;
}

bool decodeValue(__vpiHandle *handle, const s_vpi_value *source, uint64_t width,
                 PLI_INT32 exactType, std::vector<uint64_t> &value,
                 std::vector<uint64_t> &unknown) {
  if (!source) {
    setError(handle->owner, "VPI write value is null");
    return false;
  }
  TALOS_RT_TRY {
    size_t limbs = 0;
    if (!checkedWordCount(width, 64, limbs)) {
      setError(handle->owner, "invalid VPI write width");
      return false;
    }
    value.assign(limbs, 0);
    unknown.assign(limbs, 0);
    const bool realTarget = isShortRealVPIType(exactType) ||
                            exactType == vpiRealVar || exactType == vpiRealNet;
    // IEEE 1800-2023 38.34 (lrm-2023.txt:73552-73554) uses the input
    // encodings in 38.15 Table 38-3 (lrm-2023.txt:71945-71982).
    switch (source->format) {
    case vpiVectorVal:
      if (!source->value.vector)
        return false;
      for (size_t bit = 0; bit < width; ++bit) {
        size_t word = bit / 32;
        uint32_t mask = uint32_t{1} << (bit % 32);
        bool b = (source->value.vector[word].bval & mask) != 0;
        bool a = (source->value.vector[word].aval & mask) != 0;
        if (a != b)
          value[bit / 64] |= uint64_t{1} << (bit % 64);
        if (b)
          unknown[bit / 64] |= uint64_t{1} << (bit % 64);
      }
      break;
    case vpiIntVal:
      if (source->value.integer < 0)
        std::fill(value.begin(), value.end(), UINT64_MAX);
      value[0] = (value[0] & ~UINT64_C(0xffffffff)) |
                 static_cast<uint32_t>(source->value.integer);
      break;
    case vpiScalarVal:
      if (source->value.scalar == vpi1)
        value[0] = 1;
      else if (source->value.scalar == vpiX) {
        unknown[0] = 1;
      } else if (source->value.scalar == vpiZ) {
        value[0] = 1;
        unknown[0] = 1;
      } else if (source->value.scalar != vpi0) {
        setError(handle->owner, "invalid VPI scalar value");
        return false;
      }
      break;
    case vpiRealVal:
      if (!encodeRealBits(handle, exactType, width, source->value.real,
                          value[0]))
        return false;
      break;
    case vpiBinStrVal:
    case vpiOctStrVal:
    case vpiDecStrVal:
    case vpiHexStrVal: {
      if (!source->value.str) {
        setError(handle->owner, "VPI digit string is null");
        return false;
      }
      const std::string_view text(source->value.str);
      // Four bits per digit also bounds the size of a decimal magnitude.
      const unsigned digitBits = source->format == vpiBinStrVal   ? 1
                                 : source->format == vpiOctStrVal ? 3
                                                                  : 4;
      // Keep the existing binary put behavior. The new numeric formats
      // convert to real without truncating the intermediate integer.
      const bool convertToReal = realTarget && source->format != vpiBinStrVal;
      uint64_t decodedWidth = width;
      if (convertToReal) {
        size_t decodedLimbs = 0;
        if (text.size() > UINT64_MAX / digitBits) {
          setError(handle->owner, "VPI digit string exceeds host capacity",
                   vpiSystem);
          return false;
        }
        decodedWidth = std::max<uint64_t>(1, uint64_t{text.size()} * digitBits);
        if (!checkedWordCount(decodedWidth, 64, decodedLimbs)) {
          setError(handle->owner, "VPI digit string exceeds host capacity",
                   vpiSystem);
          return false;
        }
        value.assign(decodedLimbs, 0);
        unknown.assign(decodedLimbs, 0);
      }
      const bool decoded = source->format == vpiDecStrVal
                               ? decodeDecimalValue(handle, text, value)
                               : decodeRadixValue(handle, text, decodedWidth,
                                                  digitBits, value, unknown);
      if (!decoded)
        return false;
      if (convertToReal) {
        const auto number = static_cast<double>(
            logicToReal(value, unknown, decodedWidth, /*isSigned=*/false));
        value.resize(limbs);
        unknown.assign(limbs, 0);
        return encodeRealBits(handle, exactType, width, number, value[0]);
      }
      break;
    }
    case vpiStringVal:
      // 38.34 (lrm-2023.txt:73597-73598) forbids this format for real
      // variables and real system function returns.
      if (realTarget) {
        setError(handle->owner,
                 "vpiStringVal is not valid for a real VPI write");
        return false;
      }
      if (!source->value.str) {
        setError(handle->owner, "VPI string is null");
        return false;
      }
      packStringBits(source->value.str, width, value);
      break;
    case vpiTimeVal: {
      // Table 38-3 defines a two-word integer (lrm-2023.txt:71975).
      // Figure 38-14 assigns those words to vpiSimTime (73661-73668).
      const s_vpi_time *time = source->value.time;
      if (!time || time->type != vpiSimTime) {
        setError(handle->owner, "vpiTimeVal write requires vpiSimTime");
        return false;
      }
      constexpr unsigned timeWordBits = std::numeric_limits<PLI_UINT32>::digits;
      const uint64_t ticks = (uint64_t{time->high} << timeWordBits) | time->low;
      if (realTarget)
        return encodeRealBits(handle, exactType, width,
                              static_cast<double>(ticks), value[0]);
      value[0] = ticks;
      break;
    }
    default:
      setError(handle->owner, "unsupported VPI value format");
      return false;
    }
    maskValueWidth(value, width);
    maskValueWidth(unknown, width);
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not decode VPI value", vpiSystem);
    return false;
  }
}

// Resolves the executable identity of a named event handle (IEEE 1800-2023
// 37.27). The caller holds a context transaction and a managed scope.
bool namedEventID(__vpiHandle *source, uint64_t &eventID) {
  eventID = UINT64_MAX;
  VPIClassMemberBinding member{};
  auto status = talos_rt_cached_vpi_class_member(source->owner->context,
                                                 source->cursor, &member);
  if (status != TALOS_RT_OK && status != TALOS_RT_EOF) {
    setError(source->owner, "named event VPI class binding is invalid",
             vpiInternal);
    return false;
  }
  const bool staticEvent = status == TALOS_RT_OK && member.isStatic &&
                           member.staticEventID != UINT64_MAX;
  if (staticEvent) {
    eventID = member.staticEventID;
  } else {
    status = source->form == VPIObjectForm::Design
                 ? talos_rt_cached_vpi_event_binding(source->owner->context,
                                                     source->cursor, &eventID)
                 : TALOS_RT_EOF;
    if (status != TALOS_RT_OK && status != TALOS_RT_EOF) {
      setError(source->owner, "named event VPI executable binding is invalid",
               vpiInternal);
      return false;
    }
    if (status == TALOS_RT_EOF && source->form == VPIObjectForm::Design) {
      VPIEventCellBinding cell{};
      status = talos_rt_cached_vpi_event_array_cell(source->owner->context,
                                                    source->cursor, &cell);
      if (status == TALOS_RT_OK) {
        uint64_t unknown = 0;
        status =
            talos_rt_read_design_slice(source->owner->context, cell.storage,
                                       cell.bitOffset, 64, &eventID, &unknown);
        if (status != TALOS_RT_OK || unknown) {
          setError(source->owner, "named event VPI array cell read failed",
                   vpiInternal);
          return false;
        }
      } else if (status != TALOS_RT_EOF) {
        setError(source->owner, "named event VPI array binding is invalid",
                 vpiInternal);
        return false;
      }
    }
    if (status == TALOS_RT_EOF) {
      // Event variables and selected class event fields hold the executable
      // event identity. Source-only declaration anchors carry no such value.
      talos_rt_design_info_v1 info{};
      if (!infoFor(source, info))
        return false;
      if (info.type_offset == 0 || info.bit_width != 64) {
        setError(source->owner, "named event has no executable event binding",
                 vpiNotice);
        return false;
      }
      if (!readManagedStateWord(source, eventID))
        return false;
    }
  }
  return true;
}

vpiHandle namedEventWaitingProcesses(__vpiHandle *source) {
  if (source->classDefinitionOrigin) {
    setError(source->owner, "a lexical named event has no readable actual",
             vpiNotice);
    return nullptr;
  }
  ContextTransaction transaction(source->owner->context);
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(source->owner, "named event VPI query cannot enter GC scope",
             vpiInternal);
    return nullptr;
  }
  uint64_t eventID = UINT64_MAX;
  if (!namedEventID(source, eventID))
    return nullptr;
  std::vector<uint64_t> processes;
  auto status =
      talos_rt_named_event_waiters(source->owner->context, eventID, processes);
  if (status != TALOS_RT_OK) {
    setError(source->owner, "named event VPI waiter query failed",
             status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
    return nullptr;
  }
  return makeThreadIterator(source, vpiWaitingProcesses, std::move(processes));
}

// Reports a design write the runtime refused. A writable net refuses a put
// (IEEE 1800-2023 38.34) only when it is in a switch network, has a delay or
// stores charge, which change how it takes its drivers' value.
void reportWriteFailure(VPIState *state, const talos_rt_design_info_v1 &root,
                        talos_rt_status status) {
  if (status == TALOS_RT_PERMISSION_DENIED &&
      root.kind == TALOS_RT_DESIGN_RECORD_NET &&
      (root.capabilities & TALOS_RT_DESIGN_CAP_WRITE) != 0)
    setError(state,
             "writes to a net in a switch network, with a delay or with "
             "charge storage are not supported",
             vpiNotice);
  else
    setError(state, "VPI write failed");
}

// Whether a selection passes through a member of a tagged union, whose tag
// a member write would bypass (IEEE 1800-2023 7.3.2).
bool selectsTaggedUnionMember(__vpiHandle *handle) {
  talos_rt_design_info_v1 root{};
  if (talos_rt_cached_design_info(handle->owner->context, handle->cursor,
                                  &root) != TALOS_RT_OK)
    return false;
  talos_rt_design_cursor_v1 parent{root.type_offset};
  for (const VPISelectionStep &step : handle->selectionSteps) {
    talos_rt_design_type_info_v1 type{};
    if (step.memberSelection &&
        talos_rt_cached_design_type_info(handle->owner->context, parent,
                                         &type) == TALOS_RT_OK &&
        type.kind == TALOS_RT_DESIGN_TYPE_UNION &&
        (type.flags & TALOS_RT_DESIGN_TYPE_TAGGED) != 0)
      return true;
    parent = step.physicalType;
  }
  return false;
}

// Copies the low `width` bits of `from` into `to` starting at bit `offset`.
void depositBits(std::vector<uint64_t> &to, uint64_t offset,
                 const uint64_t *from, uint64_t width) {
  for (uint64_t done = 0; done < width; done += 64) {
    const uint64_t chunk = std::min<uint64_t>(64, width - done);
    const uint64_t mask =
        chunk == 64 ? ~uint64_t{0} : (uint64_t{1} << chunk) - 1;
    const uint64_t bits = from[done / 64] & mask;
    const uint64_t position = offset + done;
    const size_t word = static_cast<size_t>(position / 64);
    const unsigned shift = static_cast<unsigned>(position % 64);
    to[word] = (to[word] & ~(mask << shift)) | (bits << shift);
    if (shift != 0 && shift + chunk > 64)
      to[word + 1] =
          (to[word + 1] & ~(mask >> (64 - shift))) | (bits >> (64 - shift));
  }
}

bool prepareVPIMutationUnlocked(VPIState *state) {
  if (talos_rt_aot_prepare_vpi_mutation_unlocked(state->context) == TALOS_RT_OK)
    return true;
  setError(state, "VPI mutation could not separate native publication state",
           vpiSystem);
  return false;
}

enum class VPINetDepositScope { Declaration, ArrayElement };

bool writeSelection(
    VPIState *state, talos_rt_design_cursor_v1 storage, uint64_t offset,
    const uint64_t *value, const uint64_t *unknown, uint64_t width,
    DesignWritePropagation propagation = DesignWritePropagation::Notify,
    VPINetDepositScope scope = VPINetDepositScope::Declaration) {
  talos_rt_context *context = state->context;
  talos_rt_design_info_v1 root{};
  if (talos_rt_cached_design_info(context, storage, &root) != TALOS_RT_OK ||
      root.bit_width == 0 || offset > root.bit_width ||
      width > root.bit_width - offset) {
    setError(state, "selected VPI write has an invalid layout", vpiInternal);
    return false;
  }
  // Keep the read and the write one transaction so no other write lands
  // between them.
  ContextTransaction transaction(context);
  {
    ContextMutexLock lock(context);
    if (!prepareVPIMutationUnlocked(state))
      return false;
  }
  if (root.kind == TALOS_RT_DESIGN_RECORD_NET) {
    uint64_t stateOffset = 0;
    auto status =
        talos_rt_design_state_offset(context, storage, 0, &stateOffset);
    bool connected = false;
    if (status == TALOS_RT_OK)
      status = talos_rt_design_net_is_connected(
          context, stateOffset, stateOffset + root.bit_width, &connected);
    // IEEE 1800-2023 38.34 (lrm-2023.txt:73592-73595): a net put holds
    // against its drivers. Rewriting sibling bits would replace their
    // existing holds and could give them a different release condition.
    if (status == TALOS_RT_OK && connected) {
      // A bulk put holds each net array element until one of that
      // element's drivers changes (lrm-2023.txt:73880–73881,73896–73897).
      const bool arrayElement = scope == VPINetDepositScope::ArrayElement;
      status = talos_rt_deposit_design_nets(
          context, arrayElement ? stateOffset + offset : stateOffset,
          arrayElement ? width : root.bit_width, arrayElement ? 0 : offset,
          width, reinterpret_cast<const uint8_t *>(value),
          reinterpret_cast<const uint8_t *>(unknown), propagation);
    }
    if (status != TALOS_RT_OK)
      reportWriteFailure(state, root, status);
    if (status != TALOS_RT_OK || connected)
      return status == TALOS_RT_OK;
  }
  // For ordinary storage the observers and force masks compare old and new
  // bits, so a whole-root write publishes only changes in the selection.
  TALOS_RT_TRY {
    const size_t limbs = static_cast<size_t>((root.bit_width + 63) / 64);
    std::vector<uint64_t> rootValue(limbs), rootUnknown(limbs);
    if (talos_rt_v1_design_read(context, storage, rootValue.data(),
                                rootUnknown.data(),
                                root.bit_width) != TALOS_RT_OK) {
      setError(state, "VPI write failed");
      return false;
    }
    depositBits(rootValue, offset, value, width);
    depositBits(rootUnknown, offset, unknown, width);
    talos_rt_status status = talos_rt_write_design_value(
        context, storage, rootValue.data(), rootUnknown.data(), root.bit_width,
        propagation);
    if (status == TALOS_RT_OK &&
        propagation == DesignWritePropagation::Suppress) {
      uint64_t stateOffset = 0;
      status =
          talos_rt_design_state_offset(context, storage, offset, &stateOffset);
      if (status == TALOS_RT_OK) {
        ContextMutexLock lock(context);
        status = talos_rt_vpi_sync_quiet_change_unlocked(context, stateOffset,
                                                         width);
      }
    }
    if (status != TALOS_RT_OK)
      reportWriteFailure(state, root, status);
    return status == TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "VPI write buffer is out of memory", vpiSystem);
    return false;
  }
}

// IEEE 1800-2023 38.34: a put to a named event toggles it like `->`; the
// value is ignored and value_p may be NULL. A delay mode schedules the toggle
// (schedulePut).
vpiHandle triggerNamedEvent(__vpiHandle *handle, PLI_INT32 flags) {
  if (flags != vpiNoDelay) {
    setError(handle->owner, "a named event cannot be forced or released");
    return nullptr;
  }
  talos_rt_context *context = handle->owner->context;
  ContextTransaction transaction(context);
  {
    // IEEE 1800-2023 38.36.2: no value writes or events in the read-only
    // (Postponed) synchronization; refuse it as a VPI error rather than
    // failing the scheduler.
    ContextMutexLock lock(context);
    if (context->activeExecRegion == TALOS_RT_REGION_POSTPONED) {
      setError(handle->owner,
               "VPI writes are forbidden in the Postponed region");
      return nullptr;
    }
  }
  uint64_t eventID = UINT64_MAX;
  {
    ManagedExecutionScope managed(context);
    if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
      setError(handle->owner, "named event VPI write cannot enter GC scope",
               vpiInternal);
      return nullptr;
    }
    if (!namedEventID(handle, eventID))
      return nullptr;
  }
  {
    ContextMutexLock lock(context);
    if (!prepareVPIMutationUnlocked(handle->owner))
      return nullptr;
  }
  talos_rt_v1_scheduler_event_after(context, eventID, /*nonblocking=*/0,
                                    /*delay=*/0);
  return nullptr;
}

// The vpiNoDelay or vpiForceFlag write of a decoded value to a variable, net
// or selection. A scheduled put lands through this same write.
void writeDecodedValue(__vpiHandle *handle, talos_rt_design_cursor_v1 storage,
                       const talos_rt_design_info_v1 &info, bool selection,
                       uint64_t selectionOffset, const uint64_t *value,
                       const uint64_t *unknown, PLI_INT32 flags) {
  if (selection && flags != vpiForceFlag) {
    writeSelection(handle->owner, storage, selectionOffset, value, unknown,
                   info.bit_width);
    return;
  }
  talos_rt_context *context = handle->owner->context;
  ContextTransaction transaction(context);
  {
    ContextMutexLock lock(context);
    if (!prepareVPIMutationUnlocked(handle->owner))
      return;
  }
  talos_rt_status status;
  if (flags != vpiForceFlag)
    status = talos_rt_v1_design_write(context, storage, value, unknown,
                                      info.bit_width);
  else if (selection)
    status = talos_rt_force_design_slice(context, storage, selectionOffset,
                                         info.bit_width, value, unknown);
  else
    status = talos_rt_v1_design_force(context, storage, value, unknown,
                                      info.bit_width);
  if (status != TALOS_RT_OK && flags == vpiForceFlag)
    setError(handle->owner, "VPI force failed");
  else if (status != TALOS_RT_OK)
    reportWriteFailure(handle->owner, info, status);
}

void writeStringValue(__vpiHandle *handle, talos_rt_design_cursor_v1 storage,
                      const talos_rt_design_info_v1 &info,
                      uint64_t bitOffset, std::string_view bytes) {
  talos_rt_context *context = handle->owner->context;
  ContextTransaction transaction(context);
  ManagedExecutionScope managed(context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(handle->owner, "managed string VPI write cannot enter GC scope",
             vpiInternal);
    return;
  }
  talos_rt_string_v1 value = 0;
  ScopedManagedWordRoot root(managed.getLane(), &value);
  talos_rt_status status = root.getStatus();
  if (status == TALOS_RT_OK)
    status = talos_rt_v1_string_create(managed.getLane(), bytes.data(),
                                       bytes.size(), &value);
  if (status == TALOS_RT_OK) {
    {
      ContextMutexLock lock(context);
      if (!prepareVPIMutationUnlocked(handle->owner))
        return;
    }
    status = talos_rt_write_design_string(context, storage, bitOffset, value);
  }
  if (status != TALOS_RT_OK)
    reportWriteFailure(handle->owner, info, status);
}

// The time slot of a put with a delay mode: now plus the delay in `time`.
// IEEE 1800-2023 38.34: "The delay time before the value is set shall be
// stored in an s_vpi_time structure". A vpiSimTime delay counts simulation
// time units; "For vpiScaledRealTime, the indicated time shall be in the
// timescale associated with the object."
bool scheduledPutDueTime(__vpiHandle *handle, const s_vpi_time *time,
                         uint64_t &dueTime) {
  VPIState *state = handle->owner;
  if (!time || (time->type != vpiSimTime && time->type != vpiScaledRealTime)) {
    setError(state, "a VPI write with a delay mode needs a simulation or "
                    "scaled real time delay");
    return false;
  }
  uint64_t delay = (uint64_t{time->high} << 32) | time->low;
  if (time->type == vpiScaledRealTime) {
    if (!std::isfinite(time->real) || time->real < 0) {
      setError(state, "VPI write delay is outside simulation time range");
      return false;
    }
    int32_t precision = 0;
    if (!globalTimeExponent(state, precision))
      return false;
    auto scope = timeScopeFor(handle);
    if (!scope) {
      setError(state, "VPI object timescale metadata is unavailable",
               vpiNotice);
      return false;
    }
    long double ticks = std::round(
        static_cast<long double>(time->real) *
        std::pow(10.0L, static_cast<long double>(scope->timeUnit) - precision));
    // Comparing against 2^64 avoids an overflowing conversion where long
    // double has only double precision.
    if (!std::isfinite(ticks) || ticks < 0 || ticks >= std::ldexp(1.0L, 64)) {
      setError(state, "VPI write delay is outside simulation time range");
      return false;
    }
    delay = static_cast<uint64_t>(ticks);
  }
  if (delay > UINT64_MAX - state->context->schedulerTime) {
    setError(state, "VPI write delay overflows simulation time");
    return false;
  }
  // 4.4.2.9: once the Postponed region is reached, "it is illegal to write
  // values to any net or variable or to schedule an event in any previous
  // region within the current time slot". An event in a later time slot is
  // allowed, as registering a later callback from a read-only callback is
  // (vpi_register_cb).
  if (!delay && state->activeTimeReason == cbReadOnlySynch) {
    setError(state, "VPI writes are forbidden in the Postponed region");
    return false;
  }
  dueTime = state->context->schedulerTime + delay;
  return true;
}

/// Removes the pending put `found` from the event queue and returns it.
std::map<uint64_t, VPIScheduledPut>::node_type
takeScheduledPut(VPIState *state,
                 std::map<uint64_t, VPIScheduledPut>::iterator found) {
  const uint64_t id = found->first;
  const VPIScheduledPut &put = found->second;
  state->scheduledPutQueue.erase({put.dueTime, id});
  state->scheduledPutTargets.erase({put.target, put.dueTime, id});
  state->leasedScheduledPuts -= put.leased;
  return state->scheduledPuts.extract(found);
}

void eraseScheduledPut(VPIState *state, uint64_t id) {
  auto found = state->scheduledPuts.find(id);
  if (found != state->scheduledPuts.end())
    takeScheduledPut(state, found);
}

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
bool callbackAtRegionBoundary(const VPIState *state) {
  switch (state->activeTimeReason) {
  case cbAfterDelay:
  case cbNextSimTime:
  case cbAtStartOfSimTime:
  case cbReadWriteSynch:
  case cbAtEndOfSimTime:
    return true;
  default:
    return false;
  }
}

bool scheduledPutNeedsLease(const VPIState *state, uint64_t dueTime) {
  return dueTime != state->context->schedulerTime ||
         !callbackAtRegionBoundary(state);
}

// Holds the observation demand while any pending put needs it
// (scheduledPutNeedsLease). A run with no such put pays nothing.
void updateScheduledPutDemand(VPIState *state) {
  const bool pending = state->leasedScheduledPuts != 0;
  if (pending == state->scheduledPutDemand)
    return;
  state->scheduledPutDemand = pending;
  if (pending)
    acquireObservationDemand(state, cbNBASynch);
  else
    releaseObservationDemand(state, cbNBASynch);
}

vpiHandle makeScheduledEventHandle(VPIState *state, uint64_t id) {
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::ScheduledEvent;
    handle->cursor.offset = id;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI scheduled event handle", vpiSystem);
    return nullptr;
  }
}

// Schedules `put` with delay mode `mode` (IEEE 1800-2023 38.34) and returns
// its vpiSchedEvent handle if `returnEvent`. "If the flags argument also has
// the bit mask vpiReturnEvent, vpi_put_value() shall return a handle of type
// vpiSchedEvent to the newly scheduled event, provided there is some form of
// a delay and an event is scheduled": every delay mode schedules an event,
// including one with a zero delay, which lands in the current time slot.
talos_rt_status applyScheduledPuts(VPIState *state, uint64_t before);

vpiHandle schedulePut(VPIState *state, PLI_INT32 mode, VPIScheduledPut put,
                      bool returnEvent) {
  // The callback identifier space, so that the ID also orders the event
  // against callbacks (talos_rt_vpi_dispatch_sync_callbacks_unlocked).
  if (state->nextCallbackId == std::numeric_limits<uint64_t>::max()) {
    setError(state, "VPI callback identifier space is exhausted", vpiSystem);
    return nullptr;
  }
  const uint64_t id = state->nextCallbackId++;
  const VPIPutTarget target = put.target;
  const uint64_t dueTime = put.dueTime;
  const bool leased = scheduledPutNeedsLease(state, dueTime);
  put.leased = leased;
  // Made first: a failed put changes nothing, not even by removing events.
  vpiHandle event = nullptr;
  if (returnEvent && !(event = makeScheduledEventHandle(state, id)))
    return nullptr;
  bool scheduled = false;
  {
    ContextMutexLock lock(state->context);
    TALOS_RT_TRY {
      // vpiInertialDelay: "All scheduled events on the object shall be
      // removed before this event is scheduled." vpiTransportDelay: "All
      // events on the object scheduled for times later than this event shall
      // be removed (modified transport delay)." vpiPureTransportDelay: "No
      // events on the object shall be removed (transport delay)."
      std::vector<uint64_t> removed;
      if (mode != vpiPureTransportDelay) {
        auto &targets = state->scheduledPutTargets;
        auto entry = mode == vpiInertialDelay
                         ? targets.lower_bound({target, 0, 0})
                         : targets.upper_bound({target, dueTime, UINT64_MAX});
        for (; entry != targets.end() && !(target < std::get<0>(*entry));
             ++entry)
          removed.push_back(std::get<2>(*entry));
      }
      state->scheduledPuts.emplace(id, std::move(put));
      state->leasedScheduledPuts += leased;
      state->scheduledPutQueue.emplace(dueTime, id);
      state->scheduledPutTargets.emplace(target, dueTime, id);
      // Keep the enqueue private under the mutex until the backing has been
      // split. On failure, retain the older events and the existing deadline.
      if (!prepareVPIMutationUnlocked(state)) {
        eraseScheduledPut(state, id);
        if (event)
          state->handles.erase(reinterpret_cast<uintptr_t>(event));
        return nullptr;
      }
      // Removed once nothing can fail.
      for (uint64_t earlier : removed)
        eraseScheduledPut(state, earlier);
      state->landScheduledPuts = applyScheduledPuts;
      scheduled = true;
    }
    TALOS_RT_CATCH_ALL { eraseScheduledPut(state, id); }
    refreshSyncCallbackDeadline(state);
  }
  updateScheduledPutDemand(state);
  if (!scheduled) {
    if (event)
      state->handles.erase(reinterpret_cast<uintptr_t>(event));
    setError(state, "VPI scheduled event queue is out of memory", vpiSystem);
    return nullptr;
  }
  return event;
}

// IEEE 1800-2023 38.34: "A scheduled event can be cancelled by calling
// vpi_put_value() with obj set to the vpiSchedEvent handle and flags set to
// vpiCancelEvent. ... It shall not be an error to cancel an event that has
// already occurred. ... If an event is cancelled, it shall simply be removed
// from the event queue. Any effects that were caused by scheduling the event
// shall remain in effect (e.g., events that were cancelled due to inertial
// delay). Cancelling an event shall also free the handle to that event."
void cancelScheduledPut(vpiHandle opaque) {
  __vpiHandle *event = validate(opaque, VPIHandleKind::ScheduledEvent);
  if (!event)
    return;
  VPIState *state = event->owner;
  {
    ContextMutexLock lock(state->context);
    eraseScheduledPut(state, event->cursor.offset);
    refreshSyncCallbackDeadline(state);
  }
  updateScheduledPutDemand(state);
  state->handles.erase(reinterpret_cast<uintptr_t>(opaque));
}

// Lands the puts due in this time slot that were scheduled before callback
// (or event) ID `before`, in schedule order. A scheduled put lands like a
// nonblocking assignment, in the NBA region of its time slot (4.4.2.4, 4.5),
// where the Pre-NBA callbacks run: callbacks and puts take turns in the
// order they were registered and scheduled
// (talos_rt_vpi_dispatch_sync_callbacks_unlocked). The puts land as a batch
// of their own: processes they wake run once the batch is done (events in
// the Active region "can be processed in any order", 4.4.2.2). A zero-delay
// put made once the time slot's NBA updates are done (from a value-change
// callback they caused, or from a cbAtEndOfSimTime callback in
// Pre-Postponed) is due at once, so the time slot iterates again as for any
// new NBA event (4.5: "while (any region in [Active ... Pre-Postponed] is
// nonempty)").
//
// One difference from a nonblocking assignment remains. 4.6 b: "NBAs shall
// be performed in the order the statements were executed (see 10.4.2)", but
// a zero-delay put made before the design's nonblocking assignments pending
// in its time slot are performed lands before them, because the Pre-NBA
// stage precedes the design's NBA updates: one made in the Active region
// (from a callback such as cbValueChange, or from an imported task) or in
// Pre-NBA (from cbNBASynch). A put from cbReadWriteSynch, which runs in
// Post-NBA (syncCallbackStage), is made after those updates and lands on the
// next pass through the NBA region, after them, as 4.6 b orders it.
//
// Each lands exactly as the vpiNoDelay put of its value would at this point,
// made from a callback: the same write, net hold, force masks, publications,
// wakeups and error reporting. An event stays scheduled until it lands, so a
// callback that runs inside the batch (cbPLIError) can still cancel or remove
// a later one.
talos_rt_status applyScheduledPuts(VPIState *state, uint64_t before) {
  talos_rt_context *context = state->context;
  std::vector<uint64_t> due;
  TALOS_RT_TRY {
    for (const auto &[dueTime, id] : state->scheduledPutQueue) {
      if (dueTime > context->schedulerTime)
        break;
      if (id < before)
        due.push_back(id);
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not snapshot VPI scheduled events", vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  ++state->callbackDepth;
  context->vpiTimeCallbackActive = true;
  {
    ManagedRunHoldPause pause;
    for (uint64_t id : due) {
      auto found = state->scheduledPuts.find(id);
      if (found == state->scheduledPuts.end())
        continue;
      auto node = takeScheduledPut(state, found);
      VPIScheduledPut &put = node.mapped();
      refreshSyncCallbackDeadline(state);
      // Errors are reported as for the application's own put.
      VPICallScope vpiCallScope;
      if (put.target.namedEvent)
        (void)triggerNamedEvent(&put.object, vpiNoDelay);
      else if (put.stringValue)
        writeStringValue(&put.object, put.storage, put.info,
                         put.target.bitOffset, *put.stringValue);
      else
        writeDecodedValue(&put.object, put.storage, put.info,
                          put.target.selection, put.target.bitOffset,
                          put.value.data(), put.unknown.data(), vpiNoDelay);
      if (context->destroyPending ||
          context->schedulerFinishRequested.load(std::memory_order_relaxed))
        break;
    }
  }
  context->vpiTimeCallbackActive = false;
  runPendingReset(state);
  --state->callbackDepth;
  updateScheduledPutDemand(state);
  return TALOS_RT_OK;
}

bool readVirtualInterfaceScope(__vpiHandle *source,
                               talos_rt_design_cursor_v1 &actual,
                               talos_rt_design_semantic_type_info_v1 &info) {
  if (source->classDefinitionOrigin) {
    setError(source->owner,
             "a lexical virtual interface variable has no readable actual",
             vpiNotice);
    return false;
  }
  ContextTransaction transaction(source->owner->context);
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(source->owner, "virtual interface VPI query cannot enter GC scope",
             vpiInternal);
    return false;
  }
  // Virtual interface values carry the elaborated interface scope identity.
  // A selected modport is part of the declared semantic type, not the value.
  uint64_t scopeID = 0;
  if (!readManagedStateWord(source, scopeID) || scopeID == 0)
    return false;
  talos_rt_design_cursor_v1 semantic{};
  if (!semanticCursorFor(source, semantic) ||
      !semanticTypeInfo(source, semantic, info) ||
      info.kind != TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE) {
    setError(source->owner,
             "virtual interface VPI type metadata is unavailable", vpiInternal);
    return false;
  }
  uint32_t actualType = 0;
  if (talos_rt_cached_vpi_scope(source->owner->context, scopeID, &actual) !=
          TALOS_RT_OK ||
      talos_rt_cached_vpi_type(source->owner->context, actual, &actualType) !=
          TALOS_RT_OK ||
      actualType != vpiInterface) {
    setError(source->owner, "invalid virtual interface reference in VPI state",
             vpiInternal);
    return false;
  }
  return true;
}

vpiHandle virtualInterfaceActual(__vpiHandle *source) {
  talos_rt_design_cursor_v1 actual{};
  talos_rt_design_semantic_type_info_v1 info{};
  if (!readVirtualInterfaceScope(source, actual, info))
    return nullptr;
  uint32_t actualType = vpiInterface;
  if (info.modport_size != 0) {
    talos_rt_design_cursor_v1 modport{};
    if (talos_rt_cached_vpi_modport(source->owner->context, actual,
                                    info.modport, info.modport_size,
                                    &modport) != TALOS_RT_OK) {
      setError(source->owner,
               "virtual interface modport metadata is unavailable",
               vpiInternal);
      return nullptr;
    }
    actual = modport;
    actualType = vpiModport;
  }
  return makeHandle(source->owner, actual, actualType);
}

bool readClockingPrefix(__vpiHandle *source, uint32_t expectedKind,
                        talos_rt_design_cursor_v1 &target) {
  auto *context = source->owner->context;
  VPIRelationRange prefix{};
  uint32_t kind = 0;
  bool statement = false;
  return talos_rt_cached_vpi_relation_range(context, source->cursor, vpiPrefix,
                                            false, &prefix) == TALOS_RT_OK &&
         prefix.count == 1 &&
         talos_rt_cached_vpi_relation_target(context, prefix.first, &target,
                                             &kind,
                                             &statement) == TALOS_RT_OK &&
         !statement && kind == expectedKind;
}

bool readVirtualClockingActual(__vpiHandle *source,
                               talos_rt_design_cursor_v1 &actual) {
  auto *context = source->owner->context;
  talos_rt_design_cursor_v1 receiverCursor{};
  if (!readClockingPrefix(source, vpiVirtualInterfaceVar, receiverCursor))
    return false;
  __vpiHandle receiver;
  receiver.owner = source->owner;
  receiver.cursor = receiverCursor;
  receiver.exactVpiType = vpiVirtualInterfaceVar;
  inheritExpressionContext(receiver, *source);
  talos_rt_design_cursor_v1 scope{};
  talos_rt_design_semantic_type_info_v1 info{};
  if (!readVirtualInterfaceScope(&receiver, scope, info))
    return false;

  // IEEE 1800-2023 37.48. The selected interface instance owns the actual
  // clocking declaration, even if the variable has a modport qualification.
  VPIFixedPropertyValue name{};
  VPIRelationRange blocks{};
  if (talos_rt_cached_vpi_fixed_property(context, source->cursor, vpiName,
                                         &name) != TALOS_RT_OK ||
      talos_rt_cached_vpi_relation_range(context, scope, vpiClockingBlock, true,
                                         &blocks) != TALOS_RT_OK)
    return false;
  for (uint64_t i = 0; i != blocks.count; ++i) {
    uint32_t kind = 0;
    bool statement = false;
    talos_rt_design_cursor_v1 candidate{};
    VPIFixedPropertyValue candidateName{};
    if (talos_rt_cached_vpi_relation_target(context, blocks.first + i,
                                            &candidate, &kind,
                                            &statement) == TALOS_RT_OK &&
        !statement && kind == vpiClockingBlock &&
        talos_rt_cached_vpi_fixed_property(context, candidate, vpiName,
                                           &candidateName) == TALOS_RT_OK &&
        (candidateName.stringData == name.stringData ||
         (candidateName.stringSize == name.stringSize &&
          std::memcmp(candidateName.stringData, name.stringData,
                      name.stringSize) == 0))) {
      actual = candidate;
      return true;
    }
  }
  return false;
}

struct VPIClassReference {
  talos_rt_object_v1 *object = nullptr;
  uint64_t identity = 0;
  uint64_t logicalProcess = 0;
  talos_rt_design_cursor_v1 semantic{};
};

// The caller holds the context transaction and an active GC lane through use
// of this weak reference. A process token must never enter managed-pointer
// validation, even when its numerical value happens to look like an address.
// Capture reference identity without reporting an API error. Union views may
// contain bytes that are not a valid value of another overlapping member type;
// their metadata still exists, and value access reports that condition later.
talos_rt_status captureClassReference(__vpiHandle *source,
                                      talos_rt_gc_lane_v1 *lane, uint64_t word,
                                      talos_rt_design_cursor_v1 semantic,
                                      uint32_t semanticKind,
                                      VPIClassReference &reference) {
  if (word == 0)
    return TALOS_RT_OK;
  if (semanticKind == TALOS_RT_DESIGN_SEMANTIC_PROCESS) {
    const auto status = talos_rt_process_object_identity(
        source->owner->context, word, &reference.identity);
    if (status != TALOS_RT_OK)
      return status;
    reference.logicalProcess = word;
    reference.semantic = semantic;
  } else {
    auto *object = talos_rt_object_from_managed_word(word);
    const BuiltinClassKind expected =
        semanticKind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX
            ? BuiltinClassKind::Mailbox
        : semanticKind == TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE
            ? BuiltinClassKind::Semaphore
            : BuiltinClassKind::None;
    ManagedObjectLease lease;
    if (!object || word != talos_rt_managed_word_from_object(object) ||
        talos_rt_managed_object_acquire(lane, object,
                                        expected == BuiltinClassKind::None
                                            ? TALOS_RT_MANAGED_CLASS
                                            : TALOS_RT_MANAGED_INVALID,
                                        &lease) != TALOS_RT_OK ||
        talos_rt_managed_object_context(object) != source->owner->context ||
        (expected != BuiltinClassKind::None &&
         talos_rt_builtin_class_kind(lease) != expected))
      return TALOS_RT_INVALID_HANDLE;
    reference.object = object;
    reference.identity = talos_rt_v1_object_id(object);
    if (talos_rt_managed_object_kind(object) == TALOS_RT_MANAGED_CONTAINER)
      reference.semantic = semantic;
  }
  return reference.identity && reference.identity <= INT64_MAX
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_HANDLE;
}

bool readClassReference(__vpiHandle *source, talos_rt_gc_lane_v1 *lane,
                        VPIClassReference &reference) {
  uint64_t word = 0;
  if (!readManagedStateWord(source, word))
    return false;
  if (!word)
    return true;
  talos_rt_design_cursor_v1 semantic{};
  talos_rt_design_semantic_type_info_v1 info{};
  if (semanticCursorFor(source, semantic) &&
      !semanticTypeInfo(source, semantic, info))
    return false;
  const auto status =
      captureClassReference(source, lane, word, semantic, info.kind, reference);
  if (status == TALOS_RT_OK)
    return true;
  setError(source->owner, "invalid class reference in VPI design state",
           status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
  return false;
}

vpiHandle makeClassObjectHandle(__vpiHandle *source) {
  if (source->classDefinitionOrigin) {
    setError(source->owner, "a lexical class variable has no live class object",
             vpiNotice);
    return nullptr;
  }
  ContextTransaction transaction(source->owner->context);
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(source->owner, "class VPI query cannot enter GC scope",
             vpiInternal);
    return nullptr;
  }
  VPIClassReference reference;
  if (!readClassReference(source, managed.getLane(), reference) ||
      reference.identity == 0)
    return nullptr;
  talos_rt_design_cursor_v1 typespec{};
  bool isProtected = false;
  const auto *descriptor =
      reference.object
          ? talos_rt_managed_object_class_descriptor(reference.object)
          : nullptr;
  talos_rt_status typeStatus =
      reference.semantic.offset ? TALOS_RT_EOF
      : descriptor
          ? talos_rt_cached_vpi_class_typespec(source->owner->context,
                                               descriptor->class_id, &typespec)
          : TALOS_RT_INVALID_HANDLE;
  if ((typeStatus != TALOS_RT_OK && typeStatus != TALOS_RT_EOF) ||
      (typeStatus == TALOS_RT_OK &&
       !fixedProtectionFor(source->owner, typespec, isProtected))) {
    setError(source->owner, "class VPI type metadata is unavailable",
             vpiInternal);
    return nullptr;
  }
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = source->owner;
    handle->form = VPIObjectForm::ClassObject;
    handle->exactVpiType = vpiClassObj;
    handle->allocationScheme = vpiDynamicScheme;
    handle->dynamicObject = reference.object;
    handle->dynamicIdentity = reference.identity;
    handle->logicalProcess = reference.logicalProcess;
    handle->cursor = reference.semantic.offset ? source->cursor : typespec;
    handle->semanticCursor = reference.semantic;
    handle->protectedObject = isProtected;
    source->owner->hasDynamicHandles |= reference.object != nullptr;
    return keepHandle(source->owner, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate VPI class object handle",
             vpiSystem);
    return nullptr;
  }
}

vpiHandle classObjectTypespec(__vpiHandle *handle) {
  if (handle->semanticCursor.offset)
    return makeTypespecHandle(handle->owner, handle->cursor,
                              handle->semanticCursor, false);
  ManagedExecutionScope managed(handle->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
    return nullptr;
  ManagedObjectLease lease;
  if (talos_rt_managed_object_acquire(managed.getLane(), handle->dynamicObject,
                                      TALOS_RT_MANAGED_CLASS,
                                      &lease) != TALOS_RT_OK ||
      talos_rt_v1_object_id(handle->dynamicObject) != handle->dynamicIdentity)
    return nullptr;
  const auto *descriptor =
      talos_rt_managed_object_class_descriptor(handle->dynamicObject);
  talos_rt_design_cursor_v1 typespec{};
  if (!descriptor || talos_rt_cached_vpi_class_typespec(
                         handle->owner->context, descriptor->class_id,
                         &typespec) != TALOS_RT_OK)
    return nullptr;
  return makeHandle(handle->owner, typespec, vpiClassTypespec);
}

// Resolve the effective mailbox element type through the allocated class's
// canonical Extends chain. Display names and private payload fields do not
// participate in VPI type identity.
bool mailboxElementSemantic(__vpiHandle *source,
                            talos_rt_design_cursor_v1 &element,
                            talos_rt_design_cursor_v1 &mailboxType) {
  mailboxType = {};
  talos_rt_design_cursor_v1 semantic = source->semanticCursor;
  talos_rt_design_cursor_v1 typespec = source->cursor;
  TALOS_RT_TRY {
    std::set<uint64_t> visited;
    for (;;) {
      if (!semantic.offset &&
          talos_rt_cached_design_semantic_root(source->owner->context, typespec,
                                               &semantic) != TALOS_RT_OK)
        break;
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(source, semantic, info))
        return false;
      if (info.kind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX &&
          semanticElement(source, semantic, element)) {
        // Legacy images can omit the canonical map; scalar snapshots remain
        // available, while aggregates require the exact layout binding.
        (void)talos_rt_cached_vpi_semantic_class_typespec(
            source->owner->context, semantic, &mailboxType);
        return true;
      }
      if (info.kind != TALOS_RT_DESIGN_SEMANTIC_CLASS ||
          !visited.insert(typespec.offset).second)
        break;
      VPIRelationRange base{};
      uint32_t type = 0;
      bool statement = false;
      if (talos_rt_cached_vpi_relation_range(source->owner->context, typespec,
                                             vpiExtends, false,
                                             &base) != TALOS_RT_OK ||
          base.count != 1 ||
          talos_rt_cached_vpi_relation_target(source->owner->context,
                                              base.first, &typespec, &type,
                                              &statement) != TALOS_RT_OK ||
          type != vpiClassTypespec || statement)
        break;
      semantic = {};
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not resolve mailbox message type",
             vpiSystem);
    return false;
  }
  setError(source->owner, "mailbox message type metadata is unavailable",
           vpiNotice);
  return false;
}

vpiHandle makeSnapshotHandle(VPIState *state, talos_rt_design_cursor_v1 source,
                             std::shared_ptr<const VPISnapshotValue> value) {
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->form = VPIObjectForm::SnapshotValue;
    handle->cursor = source;
    handle->semanticCursor = value->semantic;
    handle->exactVpiType = value->exactType;
    handle->snapshot = std::move(value);
    handle->suppressSemanticDimension = handle->snapshot->bitSelection;
    // A copied aggregate owns its expression/member inventory independently
    // of class referents. Keep nested weak-reference nodes traversable after
    // collection; reading their reference validates the saved object identity.
    // Standalone class snapshots retain their established dynamic lifetime.
    if (!handle->snapshot->parent) {
      handle->dynamicObject = handle->snapshot->object;
      handle->dynamicIdentity = handle->snapshot->identity;
    }
    handle->logicalProcess = handle->snapshot->logicalProcess;
    handle->hasInfo = true;
    handle->info.kind = TALOS_RT_DESIGN_RECORD_STATIC_OBJECT;
    handle->info.bit_width = handle->snapshot->bitWidth;
    if (handle->dynamicObject) {
      ManagedExecutionScope managed(state->context);
      if (managed.getStatus() != TALOS_RT_OK || !managed.getLane() ||
          !dynamicHandleIsLive(*handle, managed.getLane())) {
        setError(state, "mailbox message references a reclaimed class object");
        return nullptr;
      }
      state->hasDynamicHandles = true;
    }
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI message handle", vpiSystem);
    return nullptr;
  }
}

std::shared_ptr<VPISnapshotValue>
snapshotMailboxValue(__vpiHandle *source, talos_rt_gc_lane_v1 *lane,
                     talos_rt_design_cursor_v1 semantic,
                     const talos_rt_element_type_v1 &element,
                     const uint8_t *bytes, bool variableView = false) {
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(source, semantic, info))
    return {};
  auto value = std::make_shared<VPISnapshotValue>();
  value->semantic = semantic;
  value->bitWidth = element.bit_width;
  const bool fourState = (element.flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
  const bool classReference = info.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS ||
                              info.kind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX ||
                              info.kind == TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE ||
                              info.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS;
  bool compatible = false;
  if (classReference) {
    value->exactType = vpiClassVar;
    value->bitWidth = 64;
    compatible =
        element.value_size == 8 &&
        element.bit_width ==
            (info.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS ? 64u : 0u) &&
        !fourState &&
        (info.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS
             ? element.kind == TALOS_RT_ELEMENT_BITS
         : info.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS
             ? element.kind == TALOS_RT_ELEMENT_CLASS_HANDLE
             : element.kind == TALOS_RT_ELEMENT_CONTAINER_HANDLE);
  } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_STRING) {
    value->isString = true;
    value->bitWidth = 64;
    value->constType = vpiStringConst;
    compatible = element.kind == TALOS_RT_ELEMENT_STRING &&
                 element.value_size == 8 && element.bit_width == 0 &&
                 !fourState;
  } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
             info.kind == TALOS_RT_DESIGN_SEMANTIC_REALTIME ||
             info.kind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL) {
    value->constType = vpiRealConst;
    const uint64_t width =
        info.kind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL ? 32 : 64;
    compatible = element.kind == TALOS_RT_ELEMENT_REAL &&
                 element.bit_width == width &&
                 element.value_size == width / 8 && !fourState;
  } else {
    switch (info.kind) {
    case TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL:
    case TALOS_RT_DESIGN_SEMANTIC_BIT:
    case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
    case TALOS_RT_DESIGN_SEMANTIC_REG:
    case TALOS_RT_DESIGN_SEMANTIC_BYTE:
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
    case TALOS_RT_DESIGN_SEMANTIC_INT:
    case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
    case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
    case TALOS_RT_DESIGN_SEMANTIC_TIME:
    case TALOS_RT_DESIGN_SEMANTIC_ENUM:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION: {
      value->integral = true;
      value->constType = vpiBinaryConst;
      uint64_t semanticWidth;
      if (talos_rt_cached_design_semantic_bit_width(source->owner->context,
                                                    semantic, &semanticWidth) !=
          TALOS_RT_OK) {
        setError(source->owner, "mailbox message has no fixed semantic width",
                 vpiInternal);
        return {};
      }
      compatible =
          (element.kind == TALOS_RT_ELEMENT_BITS ||
           element.kind == TALOS_RT_ELEMENT_LOGIC) &&
          element.bit_width == semanticWidth &&
          fourState ==
              ((info.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0 &&
               (info.flags & TALOS_RT_DESIGN_SEMANTIC_PROJECTED) == 0);
      break;
    }
    default:
      setError(source->owner,
               "mailbox message aggregate and container snapshots are not yet "
               "available",
               vpiNotice);
      return {};
    }
  }
  if (!compatible || value->bitWidth == 0 ||
      element.value_size < (value->bitWidth - 1) / 8 + 1) {
    setError(source->owner, "mailbox message type does not match its storage",
             vpiInternal);
    return {};
  }
  size_t limbs = 0;
  if (!checkedWordCount(value->bitWidth, 64, limbs)) {
    setError(source->owner, "mailbox message exceeds VPI host capacity",
             vpiSystem);
    return {};
  }
  value->value.assign(limbs, 0);
  value->unknown.assign(limbs, 0);
  const uint64_t planeBytes = (value->bitWidth - 1) / 8 + 1;
  for (uint64_t byte = 0; byte != planeBytes; ++byte) {
    const unsigned shift = static_cast<unsigned>((byte % 8) * 8);
    value->value[byte / 8] |= uint64_t{bytes[byte]} << shift;
    if (fourState)
      value->unknown[byte / 8] |= uint64_t{bytes[element.value_size + byte]}
                                  << shift;
  }
  if (const unsigned tail = value->bitWidth % 64) {
    const uint64_t mask = (uint64_t{1} << tail) - 1;
    value->value.back() &= mask;
    value->unknown.back() &= mask;
  }
  if (value->isString) {
    const uint64_t word = value->value[0];
    char scratch[8]{};
    const char *data = nullptr;
    uint64_t size = 0;
    if (talos_rt_validate_string(source->owner->context, word) != TALOS_RT_OK ||
        talos_rt_v1_string_view(word, scratch, &data, &size) != TALOS_RT_OK ||
        size > std::numeric_limits<size_t>::max() || size > UINT64_MAX / 8) {
      if (variableView) {
        value->readable = false;
        value->sizeKnown = false;
        return value;
      }
      setError(source->owner, "invalid string in mailbox message", vpiInternal);
      return {};
    }
    value->string.assign(data ? data : "", static_cast<size_t>(size));
    value->bitWidth = size * 8;
    // The managed word is no longer needed: the copied bytes carry the value.
    value->value[0] = 0;
  } else if (classReference) {
    VPIClassReference identity;
    const auto status = captureClassReference(source, lane, value->value[0],
                                              semantic, info.kind, identity);
    if (status != TALOS_RT_OK) {
      if (variableView && status != TALOS_RT_OUT_OF_MEMORY) {
        value->readable = false;
        return value;
      }
      setError(source->owner, "invalid class reference in mailbox message",
               status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
      return {};
    }
    value->object = identity.object;
    value->identity = identity.identity;
    value->logicalProcess = identity.logicalProcess;
  }
  return value;
}

// Recover the immutable native layout for one semantic node, including nodes
// hidden behind managed container handles. Scalar enum representation is
// deliberately canonicalized by the compiler and does not need a layout row.
bool messageElementDescriptor(__vpiHandle *source,
                              std::optional<VPIValueLayoutOwner> layoutOwner,
                              talos_rt_design_cursor_v1 semantic,
                              talos_rt_element_type_v1 &element) {
  element = {};
  element.version = TALOS_RT_VERSION;
  element.alignment = 1;
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(source, semantic, info))
    return false;
  const bool fourState =
      (info.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0 &&
      (info.flags & TALOS_RT_DESIGN_SEMANTIC_PROJECTED) == 0;
  uint64_t width = 0;
  if (talos_rt_cached_design_semantic_bit_width(
          source->owner->context, semantic, &width) == TALOS_RT_OK &&
      info.kind != TALOS_RT_DESIGN_SEMANTIC_REAL &&
      info.kind != TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL &&
      info.kind != TALOS_RT_DESIGN_SEMANTIC_REALTIME) {
    element.kind = fourState ? TALOS_RT_ELEMENT_LOGIC : TALOS_RT_ELEMENT_BITS;
    element.bit_width = width;
    element.value_size = (width - 1) / 8 + 1;
  } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
             info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT ||
             info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION) {
    talos_rt_design_cursor_v1 physical{};
    talos_rt_design_type_info_v1 layout{};
    if (!layoutOwner ||
        talos_rt_cached_vpi_value_element_type(source->owner->context,
                                               *layoutOwner, semantic,
                                               &physical) != TALOS_RT_OK ||
        talos_rt_cached_design_type_info(source->owner->context, physical,
                                         &layout) != TALOS_RT_OK ||
        !layout.bit_width || layout.bit_width > UINT64_MAX - 7) {
      setError(source->owner, "mailbox value has no exact storage layout",
               vpiNotice);
      return false;
    }
    element.kind = TALOS_RT_ELEMENT_AGGREGATE;
    element.value_size = (layout.bit_width + 7) / 8;
    element.bit_width = element.value_size * 8;
  } else {
    element.value_size = 8;
    switch (info.kind) {
    case TALOS_RT_DESIGN_SEMANTIC_REAL:
    case TALOS_RT_DESIGN_SEMANTIC_REALTIME:
      element.kind = TALOS_RT_ELEMENT_REAL;
      element.bit_width = 64;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL:
      element.kind = TALOS_RT_ELEMENT_REAL;
      element.bit_width = 32;
      element.value_size = 4;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_STRING:
      element.kind = TALOS_RT_ELEMENT_STRING;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_CLASS:
      element.kind = TALOS_RT_ELEMENT_CLASS_HANDLE;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_PROCESS:
      element.kind = TALOS_RT_ELEMENT_BITS;
      element.bit_width = 64;
      break;
    default:
      element.kind = TALOS_RT_ELEMENT_CONTAINER_HANDLE;
      break;
    }
  }
  if (fourState)
    element.flags |= TALOS_RT_ELEMENT_FOUR_STATE;
  return true;
}

struct VPISnapshotRequest {
  std::shared_ptr<VPISnapshotValue> parent;
  size_t ordinal = 0;
  talos_rt_design_cursor_v1 semantic{};
  talos_rt_element_type_v1 element{};
  std::vector<uint8_t> bytes;
  bool variableView = false;
  bool readable = true;
  std::string name;
  bool indexExpression = false;
  std::shared_ptr<VPISnapshotValue> prepared;
};

std::shared_ptr<VPISnapshotValue> snapshotMessageNode(
    __vpiHandle *source, talos_rt_gc_lane_v1 *lane,
    std::optional<VPIValueLayoutOwner> layoutOwner,
    talos_rt_design_cursor_v1 semantic, const talos_rt_element_type_v1 &element,
    const uint8_t *bytes, std::vector<VPISnapshotRequest> &pending,
    std::vector<std::shared_ptr<VPISnapshotValue>> &aggregates,
    bool variableView = false, bool readable = true) {
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(source, semantic, info))
    return {};
  const bool array =
      info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
      (variableView && info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY);
  const bool structure =
      info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT ||
      (variableView && info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT);
  const bool dynamic = info.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY;
  const bool queue = info.kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE;
  const bool associative = info.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY;
  const bool unionType = info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION ||
                         info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION;
  variableView |= unionType || associative;
  auto variableKind = [&]() -> uint32_t {
    const auto *access = talos::reflection::findVPIIndexedAccess(vpiUnionVar);
    return access ? indexedResultType(
                        source, *access, semantic,
                        info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
                            associative || dynamic || queue,
                        false)
                  : 0;
  };
  if (!array && !structure && !dynamic && !queue && !associative &&
      !unionType) {
    auto value = readable ? snapshotMailboxValue(source, lane, semantic,
                                                 element, bytes, variableView)
                          : std::make_shared<VPISnapshotValue>();
    if (!value)
      return {};
    value->semantic = semantic;
    value->variableView = variableView;
    value->readable &= readable;
    if (variableView)
      value->exactType = variableKind();
    if (!readable) {
      value->bitWidth =
          element.bit_width ? element.bit_width : element.value_size * 8;
      value->integral = (element.kind == TALOS_RT_ELEMENT_BITS ||
                         element.kind == TALOS_RT_ELEMENT_LOGIC) &&
                        info.kind != TALOS_RT_DESIGN_SEMANTIC_PROCESS;
      value->sizeKnown = info.kind != TALOS_RT_DESIGN_SEMANTIC_STRING;
    }
    return value;
  }
  const bool packed = info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
                      info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
                      info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION;
  auto value = packed && readable
                   ? snapshotMailboxValue(source, lane, semantic, element,
                                          bytes, variableView)
                   : std::make_shared<VPISnapshotValue>();
  if (!value)
    return {};
  value->semantic = semantic;
  value->variableView = variableView;
  value->readable = readable;
  value->exactType = variableView ? variableKind() : vpiOperation;
  value->array = array || dynamic || queue || associative;
  value->associative = associative;
  if (variableView) {
    value->sizeKnown = true;
    if (packed && !readable) {
      value->bitWidth = element.bit_width;
      value->integral = true;
    }
  } else {
    value->opType = vpiAssignmentPatternOp;
    aggregates.push_back(value);
  }
  auto append = [&](talos_rt_design_cursor_v1 childSemantic,
                    const talos_rt_element_type_v1 &childElement,
                    const uint8_t *childBytes, bool childReadable = true,
                    std::string childName = {}) {
    const uint64_t planes =
        (childElement.flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1;
    if (!childElement.value_size ||
        childElement.value_size > SIZE_MAX / planes) {
      setError(source->owner, "mailbox child exceeds host capacity", vpiSystem);
      return false;
    }
    VPISnapshotRequest request;
    request.parent = value;
    request.ordinal = value->children.size();
    request.semantic = childSemantic;
    request.element = childElement;
    request.variableView = variableView;
    request.readable = readable && childReadable;
    request.name = std::move(childName);
    request.bytes.assign(childBytes,
                         childBytes + childElement.value_size * planes);
    value->children.emplace_back();
    pending.push_back(std::move(request));
    return true;
  };
  if (dynamic || queue || associative) {
    if (element.kind != TALOS_RT_ELEMENT_CONTAINER_HANDLE ||
        element.value_size != 8 || element.bit_width != 0 ||
        (element.flags & TALOS_RT_ELEMENT_FOUR_STATE)) {
      setError(source->owner, "container message does not match its storage",
               vpiInternal);
      return {};
    }
    talos_rt_managed_word_v1 word = 0;
    std::memcpy(&word, bytes, sizeof(word));
    if (!readable) {
      value->sizeKnown = false;
      return value;
    }
    if (!word)
      return value;
    auto *object = talos_rt_object_from_managed_word(word);
    {
      ManagedObjectLease lease;
      if (word != talos_rt_managed_word_from_object(object) ||
          talos_rt_managed_object_acquire(lane, object,
                                          TALOS_RT_MANAGED_CONTAINER,
                                          &lease) != TALOS_RT_OK) {
        if (variableView) {
          value->readable = value->sizeKnown = false;
          return value;
        }
        setError(source->owner, "invalid container in mailbox message",
                 vpiInternal);
        return {};
      }
    }
    if (associative) {
      VPIAssocSnapshot copied;
      const auto status = talos_rt_assoc_snapshot(object, &copied);
      if (status != TALOS_RT_OK || !copied.element) {
        if (variableView && status != TALOS_RT_OUT_OF_MEMORY &&
            status != TALOS_RT_OUT_OF_RESOURCES) {
          value->readable = value->sizeKnown = false;
          return value;
        }
        setError(source->owner, "could not snapshot associative mailbox value",
                 status == TALOS_RT_OUT_OF_MEMORY ||
                         status == TALOS_RT_OUT_OF_RESOURCES
                     ? vpiSystem
                     : vpiInternal);
        return {};
      }
      talos_rt_design_cursor_v1 childSemantic{}, keySemantic{};
      if (!semanticElement(source, semantic, childSemantic))
        return {};
      const bool wildcard = copied.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD;
      talos_rt_element_type_v1 keyElement{};
      if (wildcard) {
        talos_rt_design_semantic_type_edge_v1 keyEdge{};
        talos_rt_design_semantic_type_info_v1 keyInfo{};
        if (info.edge_count != 2 ||
            !semanticEdge(source, semantic, 0, keyEdge) ||
            !semanticTypeInfo(source, keyEdge.child, keyInfo) ||
            keyInfo.kind != TALOS_RT_DESIGN_SEMANTIC_UNTYPED) {
          setError(source->owner, "wildcard index has a declared key type",
                   vpiInternal);
          return {};
        }
      } else {
        talos_rt_design_semantic_type_edge_v1 keyEdge{};
        if (info.edge_count != 2 || !semanticEdge(source, semantic, 0, keyEdge))
          return {};
        keySemantic = keyEdge.child;
        talos_rt_design_semantic_type_info_v1 keyInfo{};
        if (!semanticTypeInfo(source, keySemantic, keyInfo) ||
            !messageElementDescriptor(source, layoutOwner, keySemantic,
                                      keyElement))
          return {};
        bool matches = false;
        switch (copied.keyKind) {
        case TALOS_RT_ASSOC_KEY_SIGNED:
        case TALOS_RT_ASSOC_KEY_UNSIGNED:
          matches = (keyElement.kind == TALOS_RT_ELEMENT_BITS ||
                     keyElement.kind == TALOS_RT_ELEMENT_LOGIC) &&
                    keyElement.bit_width == copied.keyWidth &&
                    ((keyInfo.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0) ==
                        (copied.keyKind == TALOS_RT_ASSOC_KEY_SIGNED);
          break;
        case TALOS_RT_ASSOC_KEY_STRING:
          matches = keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_STRING;
          break;
        case TALOS_RT_ASSOC_KEY_CLASS:
          matches = keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS;
          break;
        case TALOS_RT_ASSOC_KEY_PROCESS:
          matches = keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS;
          break;
        case TALOS_RT_ASSOC_KEY_ELEMENT:
          matches =
              copied.keyElement && keyElement.kind == copied.keyElement->kind &&
              keyElement.bit_width == copied.keyElement->bit_width &&
              keyElement.value_size == copied.keyElement->value_size &&
              (keyElement.flags & TALOS_RT_ELEMENT_FOUR_STATE) ==
                  (copied.keyElement->flags & TALOS_RT_ELEMENT_FOUR_STATE);
          break;
        }
        if (!matches) {
          setError(source->owner,
                   "associative index does not match its declared type",
                   vpiInternal);
          return {};
        }
      }
      value->children.reserve(copied.entries.size());
      value->indices.reserve(copied.entries.size());
      for (auto &entry : copied.entries) {
        if (!append(childSemantic, *copied.element, entry.value.data()))
          return {};
        VPISnapshotRequest key;
        key.parent = value;
        key.ordinal = value->indices.size();
        key.semantic = keySemantic;
        key.element = keyElement;
        key.indexExpression = true;
        if (wildcard) {
          if (!entry.keyWidth || entry.keyWidth > SIZE_MAX - 63 ||
              entry.key.size() != (entry.keyWidth + 7) / 8) {
            setError(source->owner, "invalid wildcard index storage",
                     vpiInternal);
            return {};
          }
          key.prepared = std::make_shared<VPISnapshotValue>();
          auto &literal = *key.prepared;
          literal.unsignedIndex = literal.integral = true;
          literal.constType = vpiBinaryConst;
          literal.bitWidth = entry.keyWidth;
          literal.value.assign((entry.keyWidth + 63) / 64, 0);
          literal.unknown.assign(literal.value.size(), 0);
          for (size_t byte = 0; byte != entry.key.size(); ++byte)
            literal.value[byte / 8] |= uint64_t{entry.key[byte]}
                                       << ((byte % 8) * 8);
        } else {
          const uint64_t planes =
              (keyElement.flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1;
          if (!keyElement.value_size ||
              keyElement.value_size > SIZE_MAX / planes)
            return {};
          const bool integralKey =
              copied.keyKind == TALOS_RT_ASSOC_KEY_SIGNED ||
              copied.keyKind == TALOS_RT_ASSOC_KEY_UNSIGNED;
          if (entry.key.size() !=
              keyElement.value_size * (integralKey ? 1 : planes)) {
            setError(source->owner, "invalid associative index storage",
                     vpiInternal);
            return {};
          }
          key.bytes = std::move(entry.key);
          // Indices containing X/Z are never stored. A declared four-state
          // packed key therefore has a known-zero unknown plane here.
          key.bytes.resize(keyElement.value_size * planes, 0);
        }
        value->indices.emplace_back();
        pending.push_back(std::move(key));
      }
      return value;
    }
    uint32_t kind = 0;
    const talos_rt_element_type_v1 *childElement = nullptr;
    std::vector<uint8_t> contents;
    const auto status =
        talos_rt_container_snapshot(object, &kind, &childElement, contents);
    talos_rt_design_cursor_v1 childSemantic{};
    if (status != TALOS_RT_OK || !childElement ||
        kind != (dynamic ? TALOS_RT_CONTAINER_DYNAMIC_ARRAY
                         : TALOS_RT_CONTAINER_QUEUE) ||
        !semanticElement(source, semantic, childSemantic)) {
      if (variableView && status != TALOS_RT_OUT_OF_MEMORY) {
        value->readable = value->sizeKnown = false;
        return value;
      }
      setError(source->owner, "could not snapshot mailbox container value",
               status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
      return {};
    }
    const uint64_t planes =
        (childElement->flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1;
    if (!childElement->value_size ||
        childElement->value_size > SIZE_MAX / planes ||
        contents.size() % (childElement->value_size * planes)) {
      setError(source->owner, "invalid container message storage", vpiInternal);
      return {};
    }
    const size_t stride = childElement->value_size * planes;
    if (static_cast<uint64_t>(contents.size() / stride) > INT64_MAX) {
      setError(source->owner, "container snapshot exceeds index capacity",
               vpiSystem);
      return {};
    }
    value->arrayRight = static_cast<int64_t>(contents.size() / stride) - 1;
    value->children.reserve(contents.size() / stride);
    for (size_t offset = 0; offset < contents.size(); offset += stride)
      if (!append(childSemantic, *childElement, contents.data() + offset))
        return {};
    return value;
  }
  talos_rt_design_cursor_v1 physical{};
  talos_rt_design_type_info_v1 layout{};
  if (!layoutOwner ||
      talos_rt_cached_vpi_value_element_type(source->owner->context,
                                             *layoutOwner, semantic,
                                             &physical) != TALOS_RT_OK ||
      talos_rt_cached_design_type_info(source->owner->context, physical,
                                       &layout) != TALOS_RT_OK) {
    setError(source->owner, "mailbox aggregate has no exact storage layout",
             vpiNotice);
    return {};
  }
  const bool fourState = (element.flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
  if (!layout.bit_width || layout.bit_width > UINT64_MAX - 7 ||
      (packed ? element.kind !=
                    (fourState ? TALOS_RT_ELEMENT_LOGIC : TALOS_RT_ELEMENT_BITS)
              : element.kind != TALOS_RT_ELEMENT_AGGREGATE) ||
      element.value_size != (layout.bit_width + 7) / 8 ||
      element.bit_width !=
          (packed ? layout.bit_width : element.value_size * 8) ||
      fourState != ((layout.flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0)) {
    setError(source->owner, "aggregate message does not match its storage",
             vpiInternal);
    return {};
  }
  uint64_t count = layout.child_count;
  if (unionType && (info.flags & TALOS_RT_DESIGN_SEMANTIC_TAGGED)) {
    value->tagged = true;
    bool known = readable && layout.tag_bits <= 64 &&
                 layout.tag_bits <= layout.bit_width;
    uint64_t tag = 0;
    if (known)
      for (uint64_t bit = 0; bit != layout.tag_bits; ++bit) {
        const uint64_t at = layout.bit_width - layout.tag_bits + bit;
        known &= !fourState ||
                 !((bytes[element.value_size + at / 8] >> (at % 8)) & 1);
        tag |= uint64_t{(bytes[at / 8] >> (at % 8)) & 1u} << bit;
      }
    if (known && (packed ? tag < count : tag > 0 && tag <= count))
      value->activeMember = static_cast<int64_t>(packed ? tag : tag - 1);
    if (value->activeMember >= 0) {
      talos_rt_design_semantic_type_edge_v1 active{};
      if (!semanticEdge(source, semantic, value->activeMember, active))
        return {};
      value->tagName.assign(reinterpret_cast<const char *>(active.name),
                            active.name_size);
    }
  }
  uint64_t stride = 0;
  talos_rt_design_cursor_v1 arraySemantic{};
  if (array) {
    talos_rt_design_type_info_v1 child{};
    if (!semanticElement(source, semantic, arraySemantic) ||
        talos_rt_cached_design_type_info(source->owner->context,
                                         layout.element_type,
                                         &child) != TALOS_RT_OK ||
        !child.bit_width) {
      setError(source->owner, "invalid array message layout", vpiInternal);
      return {};
    }
    count = layout.range_left >= layout.range_right
                ? static_cast<uint64_t>(layout.range_left) -
                      static_cast<uint64_t>(layout.range_right) + 1
                : static_cast<uint64_t>(layout.range_right) -
                      static_cast<uint64_t>(layout.range_left) + 1;
    stride = layout.bit_width / count;
    value->arrayLeft = layout.range_left;
    value->arrayRight = layout.range_right;
  }
  if (count > SIZE_MAX) {
    setError(source->owner, "mailbox aggregate exceeds host capacity",
             vpiSystem);
    return {};
  }
  value->children.reserve(static_cast<size_t>(count));
  for (uint64_t index = 0; index != count; ++index) {
    talos_rt_design_cursor_v1 childSemantic = arraySemantic;
    uint64_t offset = (packed && array ? count - index - 1 : index) * stride;
    std::string childName;
    if (structure || unionType) {
      talos_rt_design_cursor_v1 field{};
      talos_rt_design_type_info_v1 fieldInfo{};
      talos_rt_design_semantic_type_edge_v1 edge{};
      if (talos_rt_cached_design_type_child(source->owner->context, physical,
                                            index, &field) != TALOS_RT_OK ||
          talos_rt_cached_design_type_info(source->owner->context, field,
                                           &fieldInfo) != TALOS_RT_OK ||
          !semanticEdge(source, semantic, index, edge)) {
        setError(source->owner, "invalid struct message layout", vpiInternal);
        return {};
      }
      childSemantic = edge.child;
      childName.assign(reinterpret_cast<const char *>(edge.name),
                       edge.name_size);
      offset = fieldInfo.packed_offset;
      talos_rt_design_semantic_type_info_v1 childInfo{};
      if (!semanticTypeInfo(source, childSemantic, childInfo))
        return {};
      // A void tag names a variant containing no value (7.3.2). Its declaration
      // remains in TypespecMember; there is no VPI variable kind for void.
      if (childInfo.kind == TALOS_RT_DESIGN_SEMANTIC_VOID)
        continue;
    }
    talos_rt_element_type_v1 childElement{};
    if (!messageElementDescriptor(source, layoutOwner, childSemantic,
                                  childElement))
      return {};
    const bool childFour =
        (childElement.flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
    const uint64_t childWidth = childElement.value_size * 8;
    // Field/element storage may end within its final byte (e.g. logic[2:0]);
    // copy only its semantic bits and leave the padding canonical zero.
    uint64_t copiedWidth =
        childElement.bit_width ? childElement.bit_width : childWidth;
    if (childElement.kind == TALOS_RT_ELEMENT_AGGREGATE) {
      talos_rt_design_cursor_v1 childPhysical{};
      talos_rt_design_type_info_v1 childLayout{};
      if (!layoutOwner ||
          talos_rt_cached_vpi_value_element_type(
              source->owner->context, *layoutOwner, childSemantic,
              &childPhysical) != TALOS_RT_OK ||
          talos_rt_cached_design_type_info(source->owner->context,
                                           childPhysical,
                                           &childLayout) != TALOS_RT_OK)
        return {};
      copiedWidth = childLayout.bit_width;
    }
    if (offset > layout.bit_width || copiedWidth > layout.bit_width - offset ||
        childElement.value_size > SIZE_MAX / (childFour ? 2 : 1)) {
      setError(source->owner, "mailbox field exceeds its aggregate storage",
               vpiInternal);
      return {};
    }
    std::vector<uint8_t> copied(
        static_cast<size_t>(childElement.value_size * (childFour ? 2 : 1)), 0);
    for (uint64_t bit = 0; bit != copiedWidth; ++bit) {
      const uint64_t at = offset + bit;
      if ((bytes[at / 8] >> (at % 8)) & 1)
        copied[bit / 8] |= uint8_t{1} << (bit % 8);
      if (childFour && fourState &&
          ((bytes[element.value_size + at / 8] >> (at % 8)) & 1))
        copied[childElement.value_size + bit / 8] |= uint8_t{1} << (bit % 8);
    }
    const bool childReadable =
        !value->tagged || value->activeMember == static_cast<int64_t>(index);
    if (!append(childSemantic, childElement, copied.data(), childReadable,
                std::move(childName)))
      return {};
  }
  return value;
}

std::shared_ptr<const VPISnapshotValue>
snapshotMessageValue(__vpiHandle *source, talos_rt_gc_lane_v1 *lane,
                     std::optional<VPIValueLayoutOwner> layoutOwner,
                     talos_rt_design_cursor_v1 semantic,
                     const talos_rt_element_type_v1 &element,
                     const uint8_t *bytes) {
  // Child semantic graphs are validated DAGs. An explicit work stack avoids
  // imposing a new source nesting limit or consuming the C++ call stack.
  std::vector<VPISnapshotRequest> pending;
  std::vector<std::shared_ptr<VPISnapshotValue>> aggregates;
  auto arena =
      std::make_shared<std::vector<std::shared_ptr<const VPISnapshotValue>>>();
  auto result = snapshotMessageNode(source, lane, layoutOwner, semantic,
                                    element, bytes, pending, aggregates);
  if (!result)
    return {};
  arena->push_back(result);
  while (!pending.empty()) {
    auto request = std::move(pending.back());
    pending.pop_back();
    auto child = request.prepared
                     ? std::move(request.prepared)
                     : snapshotMessageNode(
                           source, lane, layoutOwner, request.semantic,
                           request.element, request.bytes.data(), pending,
                           aggregates, request.variableView, request.readable);
    if (!child)
      return {};
    child->parent = request.parent.get();
    child->parentOrdinal = request.ordinal;
    child->indexExpression = request.indexExpression;
    if (request.parent->array && request.parent->integral && !child->array &&
        child->bitWidth == 1) {
      talos_rt_design_semantic_type_info_v1 childType{};
      if (!semanticTypeInfo(source, child->semantic, childType))
        return {};
      const bool scalarBit = childType.kind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
                             childType.kind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
                             childType.kind == TALOS_RT_DESIGN_SEMANTIC_REG;
      if (scalarBit &&
          (childType.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) == 0) {
        const auto *access =
            talos::reflection::findVPIIndexedAccess(request.parent->exactType);
        if (!access)
          return {};
        child->exactType = access->terminalResult;
        child->bitSelection = true;
        child->bitIndex =
            request.parent->arrayLeft >= request.parent->arrayRight
                ? request.parent->arrayLeft -
                      static_cast<int64_t>(request.ordinal)
                : request.parent->arrayLeft +
                      static_cast<int64_t>(request.ordinal);
      }
    }
    if (!request.name.empty())
      child->name = std::move(request.name);
    (request.indexExpression ? request.parent->indices
                             : request.parent->children)[request.ordinal] =
        child.get();
    arena->push_back(std::move(child));
  }
  // Parents were created before their descendants. Source expression size
  // excludes native padding and counts each copied value in its own width.
  for (auto it = aggregates.rbegin(); it != aggregates.rend(); ++it) {
    for (const auto &child : (*it)->children) {
      if (!child->sizeKnown)
        (*it)->sizeKnown = false;
      if (child->bitWidth > UINT64_MAX - (*it)->bitWidth) {
        setError(source->owner, "mailbox expression exceeds VPI size capacity",
                 vpiSystem);
        return {};
      }
      (*it)->bitWidth += child->bitWidth;
    }
  }
  // Aliasing pointers keep the flat arena alive for any scanned descendant.
  // Destroying it releases nodes independently rather than recursing through
  // arbitrarily nested source aggregates.
  return std::shared_ptr<const VPISnapshotValue>(arena, result.get());
}

bool snapshotPackedPrefix(__vpiHandle *source, const VPISnapshotValue &value) {
  if (value.array)
    return value.integral;
  if (value.exactType != vpiBitVar && value.exactType != vpiReg)
    return false;
  talos_rt_design_semantic_type_info_v1 info{};
  return semanticTypeInfo(source, value.semantic, info) &&
         (info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0;
}

const VPISnapshotValue *snapshotParentValue(__vpiHandle *source,
                                            const VPISnapshotValue &value) {
  const auto *parent = value.parent;
  if (!parent || value.indexExpression)
    return nullptr;
  auto aggregate = [](const VPISnapshotValue *node) {
    return node &&
           (node->exactType == vpiStructVar || node->exactType == vpiUnionVar ||
            node->exactType == vpiClassVar);
  };
  // IEEE37.17d26: prefer an aggregate or a named member prefix. Otherwise
  // cross consecutive dimensions to the largest containing packed/unpacked
  // array, stopping at the boundary between the two categories.
  if (aggregate(parent) || (!parent->name.empty() && aggregate(parent->parent)))
    return parent;
  const bool packed = snapshotPackedPrefix(source, *parent);
  if (!packed && !parent->array)
    return nullptr;
  while (parent->parent && !aggregate(parent->parent)) {
    const auto *next = parent->parent;
    if (snapshotPackedPrefix(source, *next) != packed ||
        (!packed && !next->array))
      break;
    parent = next;
    if (!parent->name.empty() && aggregate(parent->parent))
      break;
  }
  return parent;
}

bool snapshotArraySize(__vpiHandle *source, uint64_t &size) {
  size = 0;
  TALOS_RT_TRY {
    std::vector<const VPISnapshotValue *> pending{source->snapshot.get()};
    while (!pending.empty()) {
      const auto *node = pending.back();
      pending.pop_back();
      if (node->exactType != vpiRegArray || !node->array) {
        ++size;
        continue;
      }
      if (!node->sizeKnown) {
        setError(source->owner, "copied array has no known element count",
                 vpiNotice);
        return false;
      }
      pending.insert(pending.end(), node->children.begin(),
                     node->children.end());
    }
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not count copied array elements", vpiSystem);
    return false;
  }
}

vpiHandle snapshotChildren(__vpiHandle *source, PLI_INT32 selector) {
  if (source->snapshot->children.empty())
    return nullptr;
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = source->owner;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = selector;
    iterator->snapshotIterator = true;
    iterator->cursor = source->cursor;
    iterator->snapshotItems.reserve(source->snapshot->children.size());
    const auto *edge = talos::reflection::findVPITraversal(
        source->snapshot->exactType, selector,
        talos::reflection::VPITraversalMode::Iterate);
    if (!edge)
      return nullptr;
    const bool flatten = source->snapshot->exactType == vpiRegArray &&
                         (selector == vpiReg || selector == vpiMemoryWord);
    struct Frame {
      const VPISnapshotValue *node;
      size_t next = 0;
    };
    std::vector<Frame> pending{{source->snapshot.get()}};
    while (!pending.empty()) {
      auto &frame = pending.back();
      if (frame.next == frame.node->children.size()) {
        pending.pop_back();
        continue;
      }
      const auto *child = frame.node->children[frame.next++];
      if (flatten && child->exactType == vpiRegArray && child->array) {
        pending.push_back({child});
        continue;
      }
      if (talos::reflection::vpiObjectSetContains(edge->targets,
                                                  child->exactType))
        iterator->snapshotItems.emplace_back(source->snapshot, child);
    }
    if (iterator->snapshotItems.empty())
      return nullptr;
    copyUseRecipe(*iterator, *source);
    return keepHandle(source->owner, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate snapshot operand iterator",
             vpiSystem);
    return nullptr;
  }
}

// A physical box type cannot distinguish source types such as int and
// bit [31:0]. Use the exact immutable descriptor bound when the box was made.
std::shared_ptr<const VPISnapshotValue>
snapshotBoxedMessage(__vpiHandle *source, talos_rt_gc_lane_v1 *lane,
                     const uint8_t *bytes) {
  talos_rt_managed_word_v1 word = 0;
  std::memcpy(&word, bytes, sizeof(word));
  auto *box = talos_rt_object_from_managed_word(word);
  {
    ManagedObjectLease lease;
    if (!word || !box || word != talos_rt_managed_word_from_object(box) ||
        talos_rt_managed_object_acquire(lane, box, TALOS_RT_MANAGED_CONTAINER,
                                        &lease) != TALOS_RT_OK) {
      setError(source->owner, "invalid box in untyped mailbox", vpiInternal);
      return {};
    }
  }
  uint64_t typeID = 0;
  const talos_rt_element_type_v1 *element = nullptr;
  std::vector<uint8_t> contents;
  const auto status = talos_rt_box_snapshot(box, &typeID, &element, contents);
  if (status != TALOS_RT_OK || !element) {
    setError(source->owner, "could not snapshot untyped mailbox message",
             status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
    return {};
  }
  if (!typeID) {
    setError(source->owner, "boxed message has no source type metadata",
             vpiNotice);
    return {};
  }
  VPIBoxTypeBinding binding;
  if (talos_rt_cached_vpi_box_type(source->owner->context, typeID, &binding) !=
      TALOS_RT_OK) {
    setError(source->owner, "invalid boxed message type metadata", vpiInternal);
    return {};
  }
  const size_t planes = (element->flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1;
  if (!element->value_size || element->value_size > SIZE_MAX / planes ||
      contents.size() != element->value_size * planes) {
    setError(source->owner, "invalid boxed message snapshot storage",
             vpiInternal);
    return {};
  }
  return snapshotMessageValue(source, lane, binding.layout, binding.semantic,
                              *element, contents.data());
}

vpiHandle classMessages(__vpiHandle *source) {
  if (!source->dynamicObject)
    return nullptr;
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(source->owner, "VPI mailbox query cannot enter GC scope",
             vpiInternal);
    return nullptr;
  }
  {
    ManagedObjectLease lease;
    if (talos_rt_managed_object_acquire(
            managed.getLane(), source->dynamicObject, TALOS_RT_MANAGED_INVALID,
            &lease) != TALOS_RT_OK ||
        talos_rt_v1_object_id(source->dynamicObject) !=
            source->dynamicIdentity) {
      setError(source->owner, "invalid or reclaimed VPI mailbox handle");
      return nullptr;
    }
    if (talos_rt_builtin_class_kind(lease) != BuiltinClassKind::Mailbox)
      return nullptr;
  }
  talos_rt_design_cursor_v1 semantic{}, mailboxType{};
  if (!mailboxElementSemantic(source, semantic, mailboxType))
    return nullptr;
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(source, semantic, info))
    return nullptr;
  const bool untyped = info.kind == TALOS_RT_DESIGN_SEMANTIC_UNTYPED;
  std::optional<VPIValueLayoutOwner> layoutOwner;
  if (mailboxType.offset) {
    VPIValueLayoutOwner resolved;
    if (talos_rt_cached_vpi_value_layout_owner(
            source->owner->context, mailboxType, &resolved) != TALOS_RT_OK) {
      setError(source->owner, "invalid mailbox layout owner", vpiInternal);
      return nullptr;
    }
    layoutOwner = resolved;
  }
  const talos_rt_element_type_v1 *element = nullptr;
  std::vector<uint8_t> bytes;
  const auto status =
      talos_rt_mailbox_snapshot(source->dynamicObject, &element, bytes);
  if (status != TALOS_RT_OK || !element) {
    setError(source->owner, "could not snapshot VPI mailbox messages",
             status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
    return nullptr;
  }
  if (bytes.empty())
    return nullptr;
  if (untyped && (element->kind != TALOS_RT_ELEMENT_CONTAINER_HANDLE ||
                  element->value_size != sizeof(talos_rt_managed_word_v1) ||
                  element->bit_width != 0 ||
                  (element->flags & TALOS_RT_ELEMENT_FOUR_STATE))) {
    setError(source->owner, "untyped mailbox has invalid box storage",
             vpiInternal);
    return nullptr;
  }
  const uint64_t planes =
      (element->flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1;
  if (element->value_size == 0 || element->value_size > UINT64_MAX / planes ||
      bytes.size() % (element->value_size * planes) != 0) {
    setError(source->owner, "invalid mailbox snapshot storage", vpiInternal);
    return nullptr;
  }
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = source->owner;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = vpiMessages;
    iterator->snapshotIterator = true;
    iterator->cursor = source->cursor;
    copyUseRecipe(*iterator, *source);
    const size_t stride = static_cast<size_t>(element->value_size * planes);
    iterator->snapshotItems.reserve(bytes.size() / stride);
    for (size_t offset = 0; offset != bytes.size(); offset += stride) {
      auto value =
          untyped
              ? snapshotBoxedMessage(source, managed.getLane(),
                                     bytes.data() + offset)
              : snapshotMessageValue(source, managed.getLane(), layoutOwner,
                                     semantic, *element, bytes.data() + offset);
      if (!value)
        return nullptr;
      iterator->snapshotItems.push_back(std::move(value));
    }
    return keepHandle(source->owner, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate VPI mailbox snapshot",
             vpiSystem);
    return nullptr;
  }
}

vpiHandle makeReceiverHandle(__vpiHandle *source) {
  vpiHandle result = classObjectTypespec(source);
  if (auto *handle = result ? findHandle(result) : nullptr) {
    handle->form = VPIObjectForm::ClassObject;
    handle->exactVpiType = vpiClassObj;
    handle->dynamicObject = source->dynamicObject;
    handle->dynamicIdentity = source->dynamicIdentity;
    handle->frameActivation = source->frameActivation;
    handle->localDeclarationID = source->localDeclarationID;
    handle->allocationScheme = vpiDynamicScheme;
  }
  return result;
}

vpiHandle classMemberByName(__vpiHandle *source, std::string_view name) {
  talos_rt_design_cursor_v1 scope = source->cursor;
  std::set<uint64_t> visited;
  constexpr PLI_INT32 selectors[] = {
      vpiVariables,       vpiMethods,    vpiNamedEvent,
      vpiNamedEventArray, vpiConstraint, vpiParameter,
      vpiInternalScope,   vpiTypedef,    vpiClassDefn};
  for (;;) {
    if (!visited.insert(scope.offset).second)
      return nullptr;
    bool isProtected = false;
    if (!fixedProtectionFor(source->owner, scope, isProtected) || isProtected)
      return nullptr;
    for (PLI_INT32 selector : selectors) {
      VPIRelationRange range{};
      if (talos_rt_cached_vpi_relation_range(source->owner->context, scope,
                                             selector, true,
                                             &range) != TALOS_RT_OK)
        continue;
      for (uint64_t index = 0; index != range.count; ++index) {
        talos_rt_design_cursor_v1 target{};
        uint32_t type = 0;
        bool statement = false;
        const uint8_t *data = nullptr;
        uint64_t size = 0;
        if (talos_rt_cached_vpi_relation_target(
                source->owner->context, range.first + index, &target, &type,
                &statement) != TALOS_RT_OK ||
            talos_rt_cached_design_name(source->owner->context, target, &data,
                                        &size) != TALOS_RT_OK)
          return nullptr;
        std::string_view qualified(reinterpret_cast<const char *>(data), size);
        // Match the declaration name, using the same qualification convention
        // as vpiName. Traversal supplies ownership; names never infer edges.
        size_t separator = qualified.find_last_of(".:");
        std::string_view local = separator == std::string_view::npos
                                     ? qualified
                                     : qualified.substr(separator + 1);
        VPIClassMemberBinding member{};
        if (talos_rt_cached_vpi_class_member(source->owner->context, target,
                                             &member) == TALOS_RT_OK)
          local = std::string_view(reinterpret_cast<const char *>(member.name),
                                   member.nameSize);
        if (local == name)
          return makeRelatedHandle(source, target, type, statement);
      }
    }
    VPIRelationRange base{};
    if (talos_rt_cached_vpi_relation_range(source->owner->context, scope,
                                           vpiExtends, false,
                                           &base) != TALOS_RT_OK)
      return nullptr;
    uint32_t type = 0;
    bool statement = false;
    if (talos_rt_cached_vpi_relation_target(source->owner->context, base.first,
                                            &scope, &type,
                                            &statement) != TALOS_RT_OK ||
        type != vpiClassTypespec || statement)
      return nullptr;
  }
}

vpiHandle classPathByName(__vpiHandle *source, std::string_view path) {
  if (!source || path.empty() ||
      !allowProtectedSource(source, "class member lookup"))
    return nullptr;
  VPIState *state = source->owner;
  vpiHandle receiver = nullptr;
  vpiHandle result = nullptr;
  TALOS_RT_TRY {
    if (vpiTypeForHandle(source) == vpiClassVar) {
      receiver = makeClassObjectHandle(source);
      if (!receiver)
        return nullptr;
      source = findHandle(receiver);
    }
    uint32_t type = static_cast<uint32_t>(vpiTypeForHandle(source));
    bool escaped = path.front() == '\\';
    size_t end = path.find_first_of(escaped ? " \t\r\n" : ".[");
    size_t begin = escaped ? 1 : 0;
    std::string_view memberName = path.substr(begin, end - begin);
    if (type == vpiFrame)
      result = frameLocalByName(source, memberName);
    else if (type == vpiClassObj || type == vpiClassTypespec ||
             type == vpiClassDefn)
      result = classMemberByName(source, memberName);
    else if (talos::reflection::findVPITraversal(
                 type, vpiMember,
                 talos::reflection::VPITraversalMode::Iterate)) {
      talos_rt_design_cursor_v1 semantic{};
      talos_rt_design_semantic_type_info_v1 info{};
      if (semanticCursorFor(source, semantic) &&
          semanticTypeInfo(source, semantic, info))
        for (uint32_t index = 0; index != info.edge_count; ++index) {
          talos_rt_design_semantic_type_edge_v1 edge{};
          if (!semanticEdge(source, semantic, index, edge))
            break;
          if (edge.role == TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER &&
              std::string_view(reinterpret_cast<const char *>(edge.name),
                               edge.name_size) == memberName) {
            result = handleByAggregateMember(source, index);
            break;
          }
        }
    }
    size_t position = end == std::string_view::npos ? path.size() : end;
    if (escaped)
      while (position < path.size() &&
             std::isspace(static_cast<unsigned char>(path[position])))
        ++position;
    while (result && position < path.size() && path[position] == '[') {
      size_t close = path.find(']', position + 1);
      PLI_INT32 index = 0;
      if (close == std::string_view::npos ||
          !parseHierarchicalIndex(std::string(path), position + 1, close,
                                  index)) {
        source->owner->handles.erase(reinterpret_cast<uintptr_t>(result));
        result = nullptr;
        break;
      }
      vpiHandle selected = handleByIndices(result, 1, &index);
      source->owner->handles.erase(reinterpret_cast<uintptr_t>(result));
      result = selected;
      position = close + 1;
    }
    if (result && position < path.size()) {
      vpiHandle nested =
          path[position] == '.'
              ? classPathByName(findHandle(result), path.substr(position + 1))
              : nullptr;
      source->owner->handles.erase(reinterpret_cast<uintptr_t>(result));
      result = nested;
    }
    if (receiver)
      state->handles.erase(reinterpret_cast<uintptr_t>(receiver));
    return result;
  }
  TALOS_RT_CATCH_ALL {
    state->handles.erase(reinterpret_cast<uintptr_t>(result));
    state->handles.erase(reinterpret_cast<uintptr_t>(receiver));
    setError(state, "could not resolve class member name", vpiSystem);
    return nullptr;
  }
}

} // namespace

// IEEE 1800-2023 38.36.2: a next-time subscription follows the calendar.
// Stage it for Pre-Active dispatch after the new slot's Preponed sample.
talos_rt_status
talos_rt_vpi_enter_time_slot_unlocked(talos_rt_context *context) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || state != currentState())
    return TALOS_RT_INVALID_LIFECYCLE;
  TALOS_RT_TRY {
    auto &waiting = state->nextTimeCallbacks;
    while (!waiting.empty() &&
           waiting.begin()->first < context->schedulerTime) {
      uint64_t id = waiting.begin()->second;
      state->timeCallbacks.emplace(context->schedulerTime, false, id);
      state->callbacks.at(id).dueTime = context->schedulerTime;
      waiting.erase(waiting.begin());
    }
    if (waiting.empty())
      context->preponedSlotHooks &= ~kVPINextTimeSlotHook;
    refreshTimeCallbackDeadline(state);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

static talos_rt_status invokeTimeCallback(VPIState *state,
                                          const VPICallback &callback) {
  talos_rt_context *context = state->context;
  s_vpi_time time{};
  time.type = callback.time.type;
  if (time.type == vpiSimTime) {
    time.high = static_cast<PLI_UINT32>(context->schedulerTime >> 32);
    time.low = static_cast<PLI_UINT32>(context->schedulerTime);
  } else {
    time.real =
        static_cast<double>(context->schedulerTime / callback.ticksPerUnit);
  }
  s_cb_data invocation{};
  invocation.reason = callback.reason;
  invocation.cb_rtn = callback.routine;
  invocation.user_data = callback.userData;
  invocation.time = &time;
  ++state->callbackDepth;
  context->vpiTimeCallbackActive = true;
  state->activeTimeReason = callback.reason;
  talos_rt_status status = TALOS_RT_OK;
  ManagedRunHoldPause pause;
  {
    ApplicationCallback running(state);
    TALOS_RT_TRY { (void)callback.routine(&invocation); }
    TALOS_RT_CATCH_ALL {
      setError(state, "VPI callback raised an exception", vpiInternal);
      status = TALOS_RT_FATAL;
    }
  }
  state->activeTimeReason = 0;
  context->vpiTimeCallbackActive = false;
  runPendingReset(state);
  --state->callbackDepth;
  return status;
}

talos_rt_status
talos_rt_vpi_dispatch_time_callbacks_unlocked(talos_rt_context *context) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || state != currentState() || context->vpiTimeCallbackActive)
    return TALOS_RT_INVALID_LIFECYCLE;
#if TALOS_RT_VPI_SIGNALS
  // IEEE 1800-2023 38.36.3: the callbacks of signals that arrived run at this
  // safe point, ahead of timers.
  if (talos_rt_status status = deliverPendingSignals(state);
      status != TALOS_RT_OK || context->destroyPending ||
      context->schedulerFinishRequested.load(std::memory_order_relaxed))
    return status;
#else
  if (state->eventCallbackDemand && !deliverValueChanges(state, true))
    return context->schedulerStatus;
#endif
  // IEEE 1800-2023 38.36.2: cbAfterDelay runs before execution events at
  // the selected time. This is boundary work owned by the common driver,
  // including timers registered by another timer and canceled peers.
  while (!state->timeCallbacks.empty() &&
         std::get<0>(*state->timeCallbacks.begin()) <= context->schedulerTime) {
    if (context->schedulerSlotProgress == UINT64_MAX)
      return TALOS_RT_OUT_OF_RESOURCES;
    ++context->schedulerSlotProgress;
    uint64_t id = std::get<2>(*state->timeCallbacks.begin());
    VPICallback callback = state->callbacks.at(id);
    state->timeCallbacks.erase(state->timeCallbacks.begin());
    refreshTimeCallbackDeadline(state);
    talos_rt_status status = invokeTimeCallback(state, callback);
    // The callback may remove itself, release its handle, or cancel a peer.
    eraseCallback(state, id);
    if (status != TALOS_RT_OK || context->destroyPending ||
        context->schedulerFinishRequested.load(std::memory_order_relaxed))
      return status;
  }
  return TALOS_RT_OK;
}

bool talos_rt_vpi_sync_due_unlocked(talos_rt_context *context, uint32_t stage) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || state != currentState())
    return false;
  const uint64_t now = context->schedulerTime;
  if (stage == TALOS_RT_VPI_SYNC_PRE_NBA && scheduledPutDue(state, now))
    return true;
  const auto &callbacks = state->syncCallbacks;
  if (callbacks.empty() || std::get<0>(*callbacks.begin()) > now)
    return false;
  // Every due callback is normally due now: find its stage directly rather
  // than walking the earlier stages' callbacks.
  if (std::get<0>(*callbacks.begin()) == now) {
    auto stageDue = [&](uint32_t wanted) {
      auto entry = callbacks.lower_bound({now, wanted, 0});
      return entry != callbacks.end() && std::get<0>(*entry) == now &&
             std::get<1>(*entry) == wanted;
    };
    return stageDue(stage) || (stage == TALOS_RT_VPI_SYNC_READ_ONLY &&
                               stageDue(TALOS_RT_VPI_SYNC_END_TIME));
  }
  for (const auto &[dueTime, entryStage, id] : callbacks) {
    if (dueTime > now)
      return false;
    if (entryStage == stage || (stage == TALOS_RT_VPI_SYNC_READ_ONLY &&
                                entryStage == TALOS_RT_VPI_SYNC_END_TIME))
      return true;
  }
  return false;
}

talos_rt_status
talos_rt_vpi_dispatch_sync_callbacks_unlocked(talos_rt_context *context,
                                              uint32_t stage) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || state != currentState() || context->vpiTimeCallbackActive)
    return TALOS_RT_INVALID_LIFECYCLE;
  // IEEE 1800-2023 38.36.2: each synchronization callback runs once, at its
  // region of the selected time. Snapshot the due set: a callback registered
  // by one of them for this time waits for the next pass over the region.
  // Pre-Postponed callbacks can schedule more work. Return to region
  // arbitration before any Postponed read-only callback observes the slot.
  if (stage == TALOS_RT_VPI_SYNC_READ_ONLY &&
      talos_rt_vpi_sync_due_unlocked(context, TALOS_RT_VPI_SYNC_END_TIME))
    stage = TALOS_RT_VPI_SYNC_END_TIME;
  std::vector<uint64_t> due;
  TALOS_RT_TRY {
    for (const auto &[dueTime, entryStage, id] : state->syncCallbacks) {
      if (dueTime > context->schedulerTime)
        break;
      if (entryStage == stage)
        due.push_back(id);
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not snapshot VPI callbacks", vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  // Scheduled puts land where the Pre-NBA callbacks (cbNBASynch) run, in
  // the order they were scheduled and the callbacks registered: the puts
  // scheduled before the oldest due callback land now, or else the callbacks
  // registered before the oldest due put run. Either way the scheduler runs
  // the Active work they caused before it comes back here (4.5), so a
  // callback that registers itself again for this time slot cannot starve a
  // put. Post-NBA callbacks (cbReadWriteSynch) run only once Pre-NBA and the
  // NBA region are empty, so every due put lands before them.
  uint64_t firstPut = std::numeric_limits<uint64_t>::max();
  if (stage == TALOS_RT_VPI_SYNC_PRE_NBA &&
      scheduledPutDue(state, context->schedulerTime)) {
    const uint64_t firstCallback =
        due.empty() ? std::numeric_limits<uint64_t>::max()
                    : *std::min_element(due.begin(), due.end());
    firstPut = state->scheduledPutQueue.begin()->second;
    if (firstPut < firstCallback)
      return state->landScheduledPuts(state, firstCallback);
  }
  for (uint64_t id : due) {
    if (id > firstPut)
      break;
    auto found = state->callbacks.find(id);
    if (found == state->callbacks.end())
      continue;
    VPICallback callback = found->second;
    talos_rt_status status = invokeTimeCallback(state, callback);
    eraseCallback(state, id);
    if (status != TALOS_RT_OK || context->destroyPending ||
        context->schedulerFinishRequested.load(std::memory_order_relaxed))
      return status;
  }
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT const talos_rt_vpi_object_model_v1 *
talos_rt_v1_vpi_object_model(void) {
  static const talos_rt_vpi_object_model_v1 model{
      talos::reflection::vpiObjectModelImage,
      sizeof(talos::reflection::vpiObjectModelImage),
      talos::reflection::vpiObjectModelImageFingerprint};
  return &model;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_frame_enter(
    talos_rt_context *context, uint64_t codeUnitID, uint32_t originKind,
    uint64_t originID, uint64_t *outActivation) {
  if (outActivation)
    *outActivation = 0;
  if (!context || !outActivation || originKind > TALOS_RT_VPI_FRAME_DPI_EXPORT)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  talos_rt_design_cursor_v1 scope{}, origin{};
  bool originIsStatement = false;
  uint64_t lexicalCodeUnit = UINT64_MAX;
  talos_rt_status status = TALOS_RT_OK;
  TALOS_RT_TRY {
    auto owner = state->frameLexicalOwners.find(codeUnitID);
    if (owner != state->frameLexicalOwners.end()) {
      lexicalCodeUnit = owner->second.first;
      scope = owner->second.second;
    } else {
      status = talos_rt_cached_vpi_code_unit_scope(context, codeUnitID, &scope,
                                                   &lexicalCodeUnit);
      if (status != TALOS_RT_OK)
        return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
      state->frameLexicalOwners.emplace(codeUnitID,
                                        std::make_pair(lexicalCodeUnit, scope));
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
  status = talos_rt_cached_vpi_frame_origin(context, originKind, originID,
                                            &origin, &originIsStatement);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  const uint64_t process =
      sourceThread(state, context->activeLogicalProcessToken);
  const uint64_t parent = topFrame(state, process);
  if (originKind == TALOS_RT_VPI_FRAME_CODE_UNIT_SCOPE) {
    if (parent || originID != codeUnitID)
      return TALOS_RT_INVALID_FRAME;
  } else if (originKind == TALOS_RT_VPI_FRAME_DPI_EXPORT) {
    if (originID != codeUnitID || state->exports.empty())
      return TALOS_RT_INVALID_FRAME;
    const auto &dispatch = state->exports.back();
    if (dispatch.codeUnit != codeUnitID || dispatch.process != process ||
        !dispatch.ticket)
      return TALOS_RT_INVALID_FRAME;
    auto calls = state->frameCalls.find(process);
    if (calls == state->frameCalls.end() || calls->second.empty())
      return TALOS_RT_INVALID_FRAME;
    const auto &call = calls->second.back();
    if (call.ticket != dispatch.ticket ||
        call.phase != VPIFrameCallPhase::Prepared || call.parent != parent)
      return TALOS_RT_INVALID_FRAME;
  } else if (originKind == TALOS_RT_VPI_FRAME_NET_RESOLUTION) {
    status =
        talos_rt_cached_vpi_resolution_target(context, originID, codeUnitID);
    if (status != TALOS_RT_OK)
      return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  } else {
    uint64_t owner = UINT64_MAX;
    talos_rt_design_cursor_v1 checked{};
    bool callIsStatement = false;
    status = originKind == TALOS_RT_VPI_FRAME_CALL
                 ? talos_rt_cached_vpi_call(context, originID, &checked, &owner,
                                            &callIsStatement)
                 : talos_rt_cached_vpi_statement(context, originID, &checked,
                                                 &owner);
    if (status != TALOS_RT_OK)
      return status;
    talos_rt_design_cursor_v1 initialized{};
    const bool initializer = originKind == TALOS_RT_VPI_FRAME_CALL &&
                             talos_rt_cached_vpi_initializer(
                                 context, owner, &initialized) == TALOS_RT_OK;
    if ((!initializer &&
         (!parent || owner != state->frames.at(parent).lexicalCodeUnit)) ||
        (originKind == TALOS_RT_VPI_FRAME_STATEMENT_SCOPE &&
         (owner != lexicalCodeUnit ||
          codeUnitID != state->frames.at(parent).codeUnit)))
      return TALOS_RT_INVALID_FRAME;
    if (originKind == TALOS_RT_VPI_FRAME_CALL) {
      status = talos_rt_cached_vpi_call_target(context, originID, codeUnitID);
      if (status != TALOS_RT_OK)
        return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
    }
  }
  if (!state->nextFrameActivation)
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY {
    const uint64_t id = state->nextFrameActivation;
    auto [stack, createdStack] = state->frameStacks.try_emplace(process);
    struct Rollback {
      VPIState *state;
      uint64_t process;
      uint64_t id;
      bool createdStack;
      bool insertedFrame = false;
      bool committed = false;
      ~Rollback() {
        if (committed)
          return;
        if (insertedFrame)
          state->frames.erase(id);
        if (createdStack)
          state->frameStacks.erase(process);
      }
    } rollback{state, process, id, createdStack};
    rollback.insertedFrame =
        state->frames
            .emplace(id,
                     VPIFrameActivation{
                         id,
                         parent,
                         process,
                         codeUnitID,
                         lexicalCodeUnit,
                         origin,
                         {},
                         originIsStatement,
                         originKind == TALOS_RT_VPI_FRAME_STATEMENT_SCOPE
                             ? origin
                             : scope,
                         {}})
            .second;
    if (!rollback.insertedFrame)
      return TALOS_RT_OUT_OF_RESOURCES;
    stack->second.push_back(id);
    rollback.committed = true;
    ++state->nextFrameActivation;
    *outActivation = id;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

static talos_rt_status prepareVPIFrameCall(VPIState *state, uint64_t process,
                                           uint64_t parent, uint32_t originKind,
                                           uint64_t originID,
                                           uint64_t *outTicket) {
  if (!state->nextCallTicket)
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY {
    auto [calls, inserted] = state->frameCalls.try_emplace(process);
    auto &records = calls->second;
    while (!records.empty() &&
           records.back().phase == VPIFrameCallPhase::Cancelled)
      records.pop_back();
    if (!records.empty() && records.back().phase != VPIFrameCallPhase::Entered)
      return TALOS_RT_INVALID_LIFECYCLE;
    struct Rollback {
      VPIState *state;
      uint64_t process;
      bool inserted;
      bool committed = false;
      ~Rollback() {
        if (inserted && !committed)
          state->frameCalls.erase(process);
      }
    } rollback{state, process, inserted};
    uint64_t ticket = state->nextCallTicket;
    records.push_back(
        {ticket, originID, parent, originKind, 0, VPIFrameCallPhase::Prepared});
    ++state->nextCallTicket;
    *outTicket = ticket;
    rollback.committed = true;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

// A pending call is an explicit source occurrence, separate from its eventual
// activation. In particular, preparing a task call must not increase the frame
// depth that the scheduler saves for its caller.
extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_call_prepare(
    talos_rt_context *context, uint64_t callID, uint64_t *outTicket) {
  if (outTicket)
    *outTicket = 0;
  if (!context || !callID || !outTicket)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  uint64_t process = sourceThread(state, context->activeLogicalProcessToken);
  uint64_t parent = topFrame(state, process);
  talos_rt_design_cursor_v1 source{};
  uint64_t owner = 0;
  bool statement = false;
  auto status =
      talos_rt_cached_vpi_call(context, callID, &source, &owner, &statement);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  talos_rt_design_cursor_v1 initialized{};
  const bool initializer = talos_rt_cached_vpi_initializer(
                               context, owner, &initialized) == TALOS_RT_OK;
  if (!initializer &&
      (!parent || owner != state->frames.at(parent).lexicalCodeUnit))
    return TALOS_RT_INVALID_FRAME;
  status = talos_rt_cached_vpi_frame_origin(context, TALOS_RT_VPI_FRAME_CALL,
                                            callID, &source, &statement);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  return prepareVPIFrameCall(state, process, parent, TALOS_RT_VPI_FRAME_CALL,
                             callID, outTicket);
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_resolution_prepare(
    talos_rt_context *context, uint64_t netID, uint64_t *outTicket) {
  if (outTicket)
    *outTicket = 0;
  if (!context || !outTicket)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  talos_rt_design_cursor_v1 net{}, function{};
  auto status =
      talos_rt_cached_vpi_net_resolution(context, netID, &net, &function);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  const uint64_t process =
      sourceThread(state, context->activeLogicalProcessToken);
  return prepareVPIFrameCall(state, process, topFrame(state, process),
                             TALOS_RT_VPI_FRAME_NET_RESOLUTION, netID,
                             outTicket);
}

talos_rt_status
talos_rt_vpi_export_begin(talos_rt_context *context,
                          const talos_rt_export_descriptor_v1 *descriptor,
                          uint64_t *outToken) {
  if (outToken)
    *outToken = 0;
  if (!context || !descriptor || !outToken)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  if (!state->nextExportToken)
    return TALOS_RT_OUT_OF_RESOURCES;
  const uint64_t process =
      sourceThread(state, context->activeLogicalProcessToken);
  uint64_t depth = 0;
  auto stack = state->frameStacks.find(process);
  if (stack != state->frameStacks.end())
    depth = stack->second.size();
  TALOS_RT_TRY {
    state->exports.push_back({state->nextExportToken, descriptor->code_unit_id,
                              descriptor->scope_id, process, depth,
                              context->activeLogicalProcessToken,
                              bool(descriptor->flags & TALOS_RT_EXPORT_TASK)});
    *outToken = state->nextExportToken++;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

talos_rt_status talos_rt_vpi_export_task_enter(talos_rt_context *context,
                                               uint64_t executor) {
  if (!context || !executor)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || state->exports.empty() || !state->exports.back().ticket)
    return TALOS_RT_OK;
  auto &dispatch = state->exports.back();
  if (!dispatch.isTask || dispatch.executor || !dispatch.process ||
      dispatch.hostExecutor != context->activeLogicalProcessToken ||
      executor == dispatch.process || state->threadSources.count(executor))
    return TALOS_RT_INVALID_LIFECYCLE;
  auto calls = state->frameCalls.find(dispatch.process);
  if (calls == state->frameCalls.end() || calls->second.empty() ||
      calls->second.back().ticket != dispatch.ticket ||
      calls->second.back().phase != VPIFrameCallPhase::Prepared)
    return TALOS_RT_INVALID_FRAME;
  uint64_t unit = 0;
  auto status = talos_rt_logical_process_origin(context, executor, &unit);
  if (status != TALOS_RT_OK || unit != dispatch.codeUnit)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  TALOS_RT_TRY {
    state->exportExecutors.emplace(
        executor, VPIExportExecutor{dispatch.process, dispatch.frameDepth,
                                    dispatch.token});
    TALOS_RT_TRY { state->threadSources.emplace(executor, dispatch.process); }
    TALOS_RT_CATCH_ALL {
      state->exportExecutors.erase(executor);
      TALOS_RT_RETHROW;
    }
    dispatch.executor = executor;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

talos_rt_status talos_rt_vpi_export_end(talos_rt_context *context,
                                        uint64_t token) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return token ? TALOS_RT_INVALID_FRAME : TALOS_RT_OK;
  if (!token || state->exports.empty() || state->exports.back().token != token)
    return TALOS_RT_INVALID_FRAME;
  auto dispatch = state->exports.back();
  state->exports.pop_back();
  if (dispatch.executor)
    state->exportExecutors.erase(dispatch.executor);
  // Uninstrumented exports leave no frame state. An instrumented bridge that
  // exits exceptionally must not strand a callee or an unconsumed ticket.
  if (!dispatch.ticket)
    return TALOS_RT_OK;
  auto stack = state->frameStacks.find(dispatch.process);
  uint64_t depth = stack == state->frameStacks.end() ? 0 : stack->second.size();
  if (depth < dispatch.frameDepth)
    return TALOS_RT_OK; // A nonlocal disable already unwound the caller.
  auto status = talos_rt_vpi_frame_unwind_process(context, dispatch.process,
                                                  dispatch.frameDepth);
  if (status != TALOS_RT_OK)
    return status;
  auto calls = state->frameCalls.find(dispatch.process);
  if (calls != state->frameCalls.end()) {
    auto &records = calls->second;
    auto first =
        std::find_if(records.begin(), records.end(), [&](const auto &call) {
          return call.ticket == dispatch.ticket;
        });
    records.erase(first, records.end());
    if (records.empty())
      state->frameCalls.erase(calls);
  }
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_export_prepare(
    talos_rt_context *context, uint64_t codeUnitID, uint64_t *outTicket) {
  if (outTicket)
    *outTicket = 0;
  if (!context || !outTicket)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  if (state->exports.empty())
    return TALOS_RT_INVALID_LIFECYCLE;
  auto &dispatch = state->exports.back();
  if (dispatch.codeUnit != codeUnitID)
    return TALOS_RT_INVALID_ARGUMENT;
  if (dispatch.hostExecutor != context->activeLogicalProcessToken ||
      dispatch.ticket)
    return TALOS_RT_INVALID_LIFECYCLE;
  auto status = talos_rt_cached_vpi_export_target(
      context, codeUnitID, dispatch.scope, dispatch.isTask);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  status = prepareVPIFrameCall(
      state, dispatch.process, topFrame(state, dispatch.process),
      TALOS_RT_VPI_FRAME_DPI_EXPORT, codeUnitID, outTicket);
  if (status == TALOS_RT_OK)
    dispatch.ticket = *outTicket;
  return status;
}

talos_rt_status talos_rt_vpi_pending_call(talos_rt_context *context,
                                          uint64_t *outCallID) {
  if (outCallID)
    *outCallID = 0;
  if (!context || !outCallID)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  uint64_t process = sourceThread(state, context->activeLogicalProcessToken);
  auto calls = state->frameCalls.find(process);
  if (calls == state->frameCalls.end() || calls->second.empty() ||
      calls->second.back().phase != VPIFrameCallPhase::Prepared)
    return TALOS_RT_OK;
  if (topFrame(state, process) != calls->second.back().parent)
    return TALOS_RT_INVALID_FRAME;
  if (calls->second.back().originKind == TALOS_RT_VPI_FRAME_CALL)
    *outCallID = calls->second.back().originID;
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_frame_enter_prepared(talos_rt_context *context,
                                     uint64_t codeUnitID, uint32_t isTask,
                                     uint64_t *outActivation) {
  if (outActivation)
    *outActivation = 0;
  if (!context || !codeUnitID || isTask > 1 || !outActivation)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  uint64_t process = sourceThread(state, context->activeLogicalProcessToken);
  auto calls = state->frameCalls.find(process);
  if (calls == state->frameCalls.end() || calls->second.empty())
    return TALOS_RT_INVALID_FRAME;
  auto &call = calls->second.back();
  if (call.phase != VPIFrameCallPhase::Prepared ||
      topFrame(state, process) != call.parent)
    return TALOS_RT_INVALID_LIFECYCLE;
  // Check the source target before the execution transport. A function that
  // cannot implement this invocation is a bad target even if its ABI mode also
  // differs from the requested handoff.
  talos_rt_status targetStatus;
  if (call.originKind == TALOS_RT_VPI_FRAME_DPI_EXPORT) {
    if (state->exports.empty() || state->exports.back().ticket != call.ticket ||
        state->exports.back().process != process)
      return TALOS_RT_INVALID_FRAME;
    const auto &dispatch = state->exports.back();
    targetStatus =
        codeUnitID == call.originID
            ? talos_rt_cached_vpi_export_target(context, codeUnitID,
                                                dispatch.scope, dispatch.isTask)
            : TALOS_RT_EOF;
  } else {
    targetStatus = call.originKind == TALOS_RT_VPI_FRAME_CALL
                       ? talos_rt_cached_vpi_call_target(context, call.originID,
                                                         codeUnitID)
                       : talos_rt_cached_vpi_resolution_target(
                             context, call.originID, codeUnitID);
  }
  if (targetStatus != TALOS_RT_OK)
    return targetStatus == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT
                                        : targetStatus;
  bool physicalTask = false;
  auto transport = talos_rt_cached_vpi_code_unit_transport(context, codeUnitID,
                                                           &physicalTask);
  if (transport != TALOS_RT_OK)
    return transport == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : transport;
  if (physicalTask != bool(isTask))
    return TALOS_RT_INVALID_LIFECYCLE;
  if (isTask && call.originKind == TALOS_RT_VPI_FRAME_DPI_EXPORT) {
    if (state->exports.back().executor != context->activeLogicalProcessToken)
      return TALOS_RT_INVALID_FRAME;
  } else if (isTask) {
    uint64_t actualCall = 0;
    auto status = talos_rt_vpi_activation_callsite(context, &actualCall);
    if (status != TALOS_RT_OK)
      return status;
    if (actualCall != call.originID)
      return TALOS_RT_INVALID_FRAME;
  }
  auto status = talos_rt_v1_vpi_frame_enter(
      context, codeUnitID, call.originKind, call.originID, outActivation);
  if (status != TALOS_RT_OK)
    return status;
  call.callee = *outActivation;
  call.phase = VPIFrameCallPhase::Entered;
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_call_finish(talos_rt_context *context, uint64_t ticket) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return ticket ? TALOS_RT_INVALID_FRAME : TALOS_RT_OK;
  uint64_t process = sourceThread(state, context->activeLogicalProcessToken);
  auto calls = state->frameCalls.find(process);
  if (!ticket || calls == state->frameCalls.end())
    return TALOS_RT_INVALID_FRAME;
  auto &records = calls->second;
  // Disabling an enclosing scope can bypass inner call continuations. Their
  // cancelled tickets cannot become the source of a later callee activation.
  while (!records.empty() && records.back().ticket != ticket &&
         records.back().phase == VPIFrameCallPhase::Cancelled)
    records.pop_back();
  if (records.empty() || records.back().ticket != ticket)
    return TALOS_RT_INVALID_FRAME;
  const auto &call = records.back();
  if (call.phase != VPIFrameCallPhase::Cancelled &&
      (call.phase != VPIFrameCallPhase::Completed ||
       topFrame(state, process) != call.parent))
    return TALOS_RT_INVALID_LIFECYCLE;
  records.pop_back();
  if (records.empty())
    state->frameCalls.erase(calls);
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_frame_bind(
    talos_rt_context *context, uint64_t localID, uint64_t automaticReference) {
  if (!context || !localID || !automaticReference)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  const uint64_t activation =
      topFrame(state, context->activeLogicalProcessToken);
  auto frame = state->frames.find(activation);
  if (frame == state->frames.end())
    return TALOS_RT_INVALID_FRAME;
  VPIFrameLocalBinding local;
  auto status = talos_rt_cached_vpi_frame_local(context, localID, &local);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  if (local.lexicalCodeUnitID != frame->second.lexicalCodeUnit ||
      local.scope.offset != frame->second.lexicalScope.offset)
    return TALOS_RT_INVALID_FRAME;
  talos_rt_design_info_v1 info{};
  status = talos_rt_cached_design_info(context, local.declaration, &info);
  if (status != TALOS_RT_OK)
    return status;
  status = talos_rt_vpi_automatic_validate(context, automaticReference,
                                           info.bit_width);
  if (status != TALOS_RT_OK)
    return status;
  TALOS_RT_TRY {
    auto [entry, inserted] = frame->second.localReferences.emplace(
        localID, VPIFrameReference{0, automaticReference});
    return inserted || entry->second == VPIFrameReference{0, automaticReference}
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_FRAME;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_frame_bind_alias(
    talos_rt_context *context, uint64_t localID, talos_rt_object_v1 *owner,
    uint64_t payload, uint32_t managed) {
  if (!context || !localID || managed > 2 || (!managed && owner) ||
      (managed && !owner) || (managed == 2 && payload))
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  auto frame =
      state->frames.find(topFrame(state, context->activeLogicalProcessToken));
  if (frame == state->frames.end())
    return TALOS_RT_INVALID_FRAME;
  VPIFrameLocalBinding local;
  auto status = talos_rt_cached_vpi_frame_local(context, localID, &local);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  if (local.lexicalCodeUnitID != frame->second.lexicalCodeUnit ||
      local.scope.offset != frame->second.lexicalScope.offset)
    return TALOS_RT_INVALID_FRAME;
  talos_rt_design_info_v1 info{};
  status = talos_rt_cached_design_info(context, local.declaration, &info);
  if (status != TALOS_RT_OK)
    return status;
  TALOS_RT_TRY {
    ManagedExecutionScope execution(context);
    if (execution.getStatus() != TALOS_RT_OK)
      return execution.getStatus();
    if (managed && !talos_rt_managed_object_belongs_to(context, owner))
      return TALOS_RT_INVALID_HANDLE;
    VPIFrameReference reference{managed + 1, payload, owner,
                                managed ? talos_rt_v1_object_id(owner) : 0};
    status = readFrameReference(state, reference, local.declaration, info, 0,
                                info.bit_width, nullptr, nullptr);
    if (status != TALOS_RT_OK)
      return status;
    auto [entry, inserted] =
        frame->second.localReferences.emplace(localID, reference);
    return inserted || entry->second == reference ? TALOS_RT_OK
                                                  : TALOS_RT_INVALID_FRAME;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_frame_checkpoint(
    talos_rt_context *context, uint64_t statementID) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  const uint64_t id = topFrame(state, context->activeLogicalProcessToken);
  if (!id)
    return TALOS_RT_INVALID_FRAME;
  auto &frame = state->frames.at(id);
  if (!statementID) {
    frame.statement = {};
    frame.statementUnavailable = true;
    return TALOS_RT_OK;
  }
  talos_rt_design_cursor_v1 statement{};
  uint64_t owner = UINT64_MAX;
  const auto status =
      talos_rt_cached_vpi_statement(context, statementID, &statement, &owner);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  if (owner != frame.lexicalCodeUnit)
    return TALOS_RT_INVALID_FRAME;
  frame.statement = statement;
  frame.statementUnavailable = false;
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_vpi_frame_unwind_process(talos_rt_context *context,
                                                  uint64_t logicalProcess,
                                                  uint64_t depth) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  auto alias = state->exportExecutors.find(logicalProcess);
  const bool exported = alias != state->exportExecutors.end();
  if (exported) {
    depth = std::max(depth, alias->second.baseDepth);
    logicalProcess = alias->second.source;
  }
  auto stack = state->frameStacks.find(logicalProcess);
  if (stack == state->frameStacks.end()) {
    if (!depth && !exported)
      state->frameCalls.erase(logicalProcess);
    // The importing source may already have been disabled while the export
    // executor was queued. Never reconstruct its exited prefix.
    return depth && !exported ? TALOS_RT_INVALID_FRAME : TALOS_RT_OK;
  }
  if (depth > stack->second.size())
    return exported ? TALOS_RT_OK : TALOS_RT_INVALID_FRAME;
  bool changed = depth != stack->second.size();
  while (stack->second.size() > depth) {
    state->frames.erase(stack->second.back());
    stack->second.pop_back();
  }
  if (stack->second.empty())
    state->frameStacks.erase(stack);
  if (!depth && !exported) {
    state->frameCalls.erase(logicalProcess);
  } else if (auto calls = state->frameCalls.find(logicalProcess);
             calls != state->frameCalls.end()) {
    for (auto &call : calls->second) {
      if (call.parent && !state->frames.count(call.parent))
        call.phase = VPIFrameCallPhase::Cancelled;
      else if (call.phase == VPIFrameCallPhase::Entered &&
               !state->frames.count(call.callee))
        call.phase = VPIFrameCallPhase::Completed;
    }
  }
  if (changed)
    ++state->frameGeneration;
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_frame_unwind(talos_rt_context *context, uint64_t depth) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  return talos_rt_vpi_frame_unwind_process(
      context, context->activeLogicalProcessToken, depth);
}

talos_rt_status talos_rt_vpi_frame_depth_process(talos_rt_context *context,
                                                 uint64_t logicalProcess,
                                                 uint64_t *outDepth) {
  if (outDepth)
    *outDepth = 0;
  if (!context || !outDepth)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  logicalProcess = sourceThread(state, logicalProcess);
  auto stack = state->frameStacks.find(logicalProcess);
  if (stack != state->frameStacks.end())
    *outDepth = stack->second.size();
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_frame_depth(talos_rt_context *context, uint64_t *outDepth) {
  if (outDepth)
    *outDepth = 0;
  if (!context || !outDepth)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  return talos_rt_vpi_frame_depth_process(
      context, context->activeLogicalProcessToken, outDepth);
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_frame_leave(talos_rt_context *context, uint64_t activation) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return activation ? TALOS_RT_INVALID_FRAME : TALOS_RT_OK;
  const uint64_t process =
      sourceThread(state, context->activeLogicalProcessToken);
  if (!activation || topFrame(state, process) != activation)
    return TALOS_RT_INVALID_FRAME;
  // A resolution or initializer call may have no procedural parent. Its normal
  // return must retain the completed ticket until the generated caller reaches
  // call_finish; abrupt process unwinding still discards every pending call.
  if (state->frameStacks.at(process).size() == 1) {
    auto calls = state->frameCalls.find(process);
    if (calls != state->frameCalls.end() && !calls->second.empty()) {
      auto &call = calls->second.back();
      if (!call.parent && call.callee == activation &&
          call.phase == VPIFrameCallPhase::Entered) {
        state->frames.erase(activation);
        state->frameStacks.erase(process);
        call.phase = VPIFrameCallPhase::Completed;
        ++state->frameGeneration;
        return TALOS_RT_OK;
      }
    }
  }
  return talos_rt_vpi_frame_unwind_process(
      context, process, state->frameStacks.at(process).size() - 1);
}

/// Delivers cbInteractiveScopeChange for a $scope (D.11). Reached only through
/// VPIState::announceInteractiveScope, so a build that never starts VPI does
/// not link the name lookup and what it reaches.
static void announceInteractiveScope(VPIState *state,
                                     const std::string &path) noexcept {
  // IEEE 1800-2023 38.36.3: obj is a handle to the new scope. The lookup is
  // the runtime's, not an application call: it neither changes the error
  // status vpi_chk_error reports nor delivers cbPLIError.
  struct RuntimeLookup {
    VPIState *state;
    const int level;
    const std::string message;
    const std::string code;
    explicit RuntimeLookup(VPIState *state)
        : state(state), level(state->errorLevel), message(state->errorMessage),
          code(state->errorCode) {
      ++state->callDepth;
    }
    ~RuntimeLookup() {
      --state->callDepth;
      state->errorLevel = level;
      state->errorMessage = message;
      state->errorCode = code;
    }
  };
  if (state->scopeChangeCallbacks == 0 || state->deliveringScopeChange)
    return;
  TALOS_RT_TRY {
    std::string name = path;
    vpiHandle scope = nullptr;
    {
      RuntimeLookup lookup(state);
      scope = vpi_handle_by_name(name.data(), nullptr);
    }
    // The handle is valid during the callbacks. A scope vpi_handle_by_name
    // cannot find (D.11 allows any named block, but blocks inside procedures
    // are reached only through their statements) still changes: obj is then
    // NULL.
    state->deliveringScopeChange = true;
    (void)dispatchOutsideCall(state, cbInteractiveScopeChange, scope);
    state->deliveringScopeChange = false;
    if (scope) {
      RuntimeLookup release(state);
      (void)vpi_release_handle(scope);
    }
  }
  TALOS_RT_CATCH_ALL { state->deliveringScopeChange = false; }
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_startup(talos_rt_context *context, const char *const *modules,
                        uint64_t moduleCount) {
  if (!context || (moduleCount != 0 && !modules) || context->vpiState ||
      boundState())
    return TALOS_RT_INVALID_ARGUMENT;
  if (!activeSlot) {
    TALOS_RT_TRY { activeSlotOwner = std::make_shared<VPIActiveSlot>(); }
    TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_MEMORY; }
    activeSlot = activeSlotOwner.get();
  }
  if (!context->execution ||
      (context->execution->flags & TALOS_RT_EXECUTION_VPI_READ) == 0)
    return TALOS_RT_PERMISSION_DENIED;
  std::unique_ptr<VPIState> state;
  TALOS_RT_TRY { state = std::make_unique<VPIState>(); }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_MEMORY; }
  state->context = context;
  state->ownerSlot = activeSlotOwner;
  state->simulationThread = TalosContextMutex::threadTag();
  state->announceInteractiveScope = announceInteractiveScope;
  activeSlot->state.store(state.get(), std::memory_order_release);
  ActiveStateGuard bindingGuard(state.get());
  for (uint64_t moduleIndex = 0; moduleIndex != moduleCount; ++moduleIndex) {
    const char *name = modules[moduleIndex];
    if (!name || !*name)
      return TALOS_RT_INVALID_ARGUMENT;
#if !defined(TALOS_RT_VPI_DYNAMIC_STARTUP)
    // Same status as a failed dlopen, because that is what happened from the
    // caller's side; the message carries the reason it can never succeed here.
    setError(state.get(),
             "loading VPI startup modules requires a dynamic loader, which "
             "this target does not provide",
             vpiSystem);
    return TALOS_RT_IO_ERROR;
#else
#if defined(_WIN32)
    std::wstring moduleName;
    TALOS_RT_TRY { moduleName = std::filesystem::u8path(name).wstring(); }
    TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(0, moduleName.c_str(), &module)) {
      std::string diagnostic = std::system_category().message(GetLastError());
      setError(state.get(), diagnostic.c_str(), vpiSystem);
      return TALOS_RT_IO_ERROR;
    }
    std::unique_ptr<void, DynamicModuleCloser> moduleGuard(module);
    void *symbol = reinterpret_cast<void *>(
        GetProcAddress(module, "vlog_startup_routines"));
    if (!symbol) {
      setError(state.get(), "VPI startup table is missing", vpiSystem);
      return TALOS_RT_INVALID_DESIGN;
    }
    MEMORY_BASIC_INFORMATION region{};
    if (!VirtualQuery(symbol, &region, sizeof(region)) ||
        region.State != MEM_COMMIT ||
        (region.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
        reinterpret_cast<uintptr_t>(symbol) % alignof(void *) != 0) {
      setError(state.get(), "VPI startup table is not readable");
      return TALOS_RT_INVALID_DESIGN;
    }
    if (region.AllocationBase != static_cast<void *>(module)) {
      setError(state.get(), "VPI startup table belongs to a different module",
               vpiSystem);
      return TALOS_RT_INVALID_DESIGN;
    }
    size_t available =
        region.RegionSize - (static_cast<const char *>(symbol) -
                             static_cast<const char *>(region.BaseAddress));
    size_t entries = std::min<size_t>(available / sizeof(void *), 65536);
    if (!entries) {
      setError(state.get(), "VPI startup table has no bounded PE storage");
      return TALOS_RT_INVALID_DESIGN;
    }
#else
    int loaderFlags = RTLD_LAZY | RTLD_NOLOAD;
#if defined(__APPLE__)
    loaderFlags |= RTLD_FIRST;
#endif
    void *module = dlopen(name, loaderFlags);
    if (!module) {
      setError(state.get(), dlerror(), vpiSystem);
      return TALOS_RT_IO_ERROR;
    }
    std::unique_ptr<void, DynamicModuleCloser> moduleGuard(module);
    dlerror();
    void *symbol = dlsym(moduleGuard.get(), "vlog_startup_routines");
    const char *symbolError = dlerror();
    if (!symbol || symbolError) {
      setError(state.get(),
               symbolError ? symbolError : "VPI startup table is missing",
               vpiSystem);
      return TALOS_RT_INVALID_DESIGN;
    }
#if defined(__APPLE__)
    mach_vm_address_t address = reinterpret_cast<uintptr_t>(symbol);
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t region{};
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t memoryObject = MACH_PORT_NULL;
    kern_return_t status = mach_vm_region(
        mach_task_self(), &address, &size, VM_REGION_BASIC_INFO_64,
        reinterpret_cast<vm_region_info_t>(&region), &count, &memoryObject);
    if (memoryObject != MACH_PORT_NULL)
      mach_port_deallocate(mach_task_self(), memoryObject);
    uintptr_t table = reinterpret_cast<uintptr_t>(symbol);
    if (status != KERN_SUCCESS || !(region.protection & VM_PROT_READ) ||
        table < address || table - address >= size ||
        table % alignof(void *) != 0) {
      setError(state.get(), "VPI startup table has no readable Mach-O storage");
      return TALOS_RT_INVALID_DESIGN;
    }
    size_t entries =
        std::min<size_t>((size - (table - address)) / sizeof(void *), 65536);
#else
    size_t entries = 0;
    Dl_info addressInfo{};
    void *extra = nullptr;
    if (dladdr1(symbol, &addressInfo, &extra, RTLD_DL_SYMENT) != 0 && extra) {
      link_map *loadedModule = nullptr;
      void *tableModule = nullptr;
      if (dlinfo(module, RTLD_DI_LINKMAP, &loadedModule) != 0 ||
          dladdr1(symbol, &addressInfo, &tableModule, RTLD_DL_LINKMAP) == 0 ||
          !loadedModule || tableModule != loadedModule) {
        setError(state.get(), "VPI startup table belongs to a different module",
                 vpiSystem);
        return TALOS_RT_INVALID_DESIGN;
      }
      const auto *elfSymbol = static_cast<const Elf64_Sym *>(extra);
      entries = static_cast<size_t>(elfSymbol->st_size / sizeof(void *));
    }
    if (entries == 0 || entries > 65536) {
      setError(state.get(), "VPI startup table has no bounded ELF symbol size");
      return TALOS_RT_INVALID_DESIGN;
    }
#endif
#endif
    auto *routines = static_cast<void (**)(void)>(symbol);
    bool terminated = false;
    bool routineFailed = false;
    for (size_t index = 0; index != entries; ++index) {
      if (!routines[index]) {
        terminated = true;
        break;
      }
      TALOS_RT_TRY { routines[index](); }
      TALOS_RT_CATCH_ALL {
        setError(state.get(), "VPI startup routine raised an exception",
                 vpiInternal);
        routineFailed = true;
        break;
      }
      if (state->unsupportedStartup)
        break;
    }
    if (!terminated || routineFailed || state->unsupportedStartup) {
      if (!terminated && !routineFailed)
        setError(state.get(), "VPI startup table is not null terminated");
      return TALOS_RT_INVALID_DESIGN;
    }
#endif
  }
  state->phase = VPIPhase::BeforeEndCompile;
  // Ownership moves only after all startup modules have succeeded.
  context->vpiState = state.release();
  bindingGuard.release();
  return TALOS_RT_OK;
}

// A callback may make further VPI calls, including nested callbacks. Keep the
// running call scoped independently of any handle the application holds.
class ActiveUserTask {
public:
  ActiveUserTask(VPIState &state, uint32_t slot)
      : state(state), previous(std::exchange(state.activeUserTask, slot)) {}
  ~ActiveUserTask() { state.activeUserTask = previous; }
  ActiveUserTask(const ActiveUserTask &) = delete;
  ActiveUserTask &operator=(const ActiveUserTask &) = delete;

private:
  VPIState &state;
  uint32_t previous;
};

// The bound site of a user-defined system task call handle.
VPIUserTaskSite *userTaskForHandle(__vpiHandle *handle) {
  if (!handle || handle->form != VPIObjectForm::Design)
    return nullptr;
  VPIState &state = *handle->owner;
  if (state.userTasksByCursor.empty())
    return nullptr;
  uint64_t offset = handle->cursor.offset;
  auto found = std::lower_bound(
      state.userTasksByCursor.begin(), state.userTasksByCursor.end(), offset,
      [&](uint32_t slot, uint64_t value) {
        return state.userTasks[slot].cursor.offset < value;
      });
  if (found == state.userTasksByCursor.end())
    return nullptr;
  VPIUserTaskSite &site = state.userTasks[*found];
  return site.cursor.offset == offset ? &site : nullptr;
}

talos_rt_status applyCompiletfTermination(VPIState &state, uint32_t slot,
                                         VPIState::CompiletfTermination request) {
  bool finish = request.operation == vpiFinish;
  // Match the HDL termination diagnostic at time zero (IEEE 1800-2023
  // 20.2, Table 20-1, lines 40758–40768). Use the SV call site's provenance.
  if (request.diagnostic != 0) {
    const uint8_t *file = nullptr;
    uint64_t fileSize = 0;
    uint32_t line = 0, column = 0;
    const char *name = finish ? "$finish" : "$stop";
    if (talos_rt_cached_design_source(state.context,
                                      state.userTasks[slot].cursor, &file,
                                      &fileSize, &line, &column) != TALOS_RT_OK ||
        fileSize == 0) {
      std::fprintf(stderr, "%s: <unknown>:0: simulation time 0\n", name);
    } else {
      std::fprintf(stderr, "%s: %.*s:%u: simulation time 0\n", name,
                   static_cast<int>(std::min<uint64_t>(fileSize, INT_MAX)),
                   reinterpret_cast<const char *>(file), line);
    }
  }
  return finish ? talos_rt_v1_scheduler_finish(state.context, request.diagnostic)
                : talos_rt_v1_scheduler_stop(state.context, request.diagnostic);
}

talos_rt_status invokeUserSystemTask(VPIState &state, uint32_t slot,
                                     bool compiling) {
  const VPISystemTf &registration = *state.userTasks[slot].registration;
  auto routine = compiling ? registration.compiletf : registration.calltf;
  if (!routine)
    return TALOS_RT_OK;
  talos_rt_status status = TALOS_RT_OK;
  ++state.callbackDepth;
  {
    ManagedRunHoldPause pause;
    ApplicationCallback running(&state);
    // IEEE 1800-2023 37.42 detail 3: the task invoked this routine. A
    // value-change callback dispatched after it returns has no such call.
    ActiveUserTask active(state, slot);
    // IEEE 1800-2023 36.8.4: user_data is the routine's only argument. The
    // routine's C return value carries nothing for a task.
    TALOS_RT_TRY { (void)routine(registration.userData); }
    TALOS_RT_CATCH_ALL {
      const char *message = compiling ? "VPI compiletf raised an exception"
                                      : "VPI calltf raised an exception";
      setError(&state, message, vpiInternal);
      setLastError(state.context, message);
      status = TALOS_RT_FATAL;
    }
  }
  runPendingReset(&state);
  --state.callbackDepth;
  if (compiling) {
    auto request = std::exchange(state.compiletfTermination, std::nullopt);
    return request && status == TALOS_RT_OK
               ? applyCompiletfTermination(state, slot, *request)
               : status;
  }
  if (status != TALOS_RT_OK)
    return status;
  // Value changes the routine made are delivered once it returns, as after
  // an imported DPI call.
  return talos_rt_vpi_after_client_return(state.context, status);
}

// IEEE 1800-2023 38.36.3: "For cbUnresolvedSystf, user_data shall point to
// the name of the unresolved task or system function."
talos_rt_status dispatchUnresolvedSystf(VPIState &state, std::string &name) {
  std::vector<uint64_t> scheduled;
  TALOS_RT_TRY { scheduled = state.callbackOrder; }
  TALOS_RT_CATCH_ALL {
    setError(&state, "could not snapshot VPI callbacks", vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  talos_rt_status status = TALOS_RT_OK;
  ++state.callbackDepth;
  for (uint64_t id : scheduled) {
    auto found = state.callbacks.find(id);
    if (found == state.callbacks.end() ||
        found->second.reason != cbUnresolvedSystf)
      continue;
    s_cb_data invocation{};
    invocation.reason = cbUnresolvedSystf;
    invocation.cb_rtn = found->second.routine;
    invocation.user_data = name.data();
    ManagedRunHoldPause pause;
    {
      ApplicationCallback running(&state);
      TALOS_RT_TRY { (void)invocation.cb_rtn(&invocation); }
      TALOS_RT_CATCH_ALL {
        setError(&state, "VPI callback raised an exception", vpiInternal);
        status = TALOS_RT_FATAL;
      }
    }
    runPendingReset(&state);
  }
  --state.callbackDepth;
  return status;
}

// IEEE 1800-2023 36.9.1: startup routines register the user-defined system
// tasks; bind each source call to its registration, then run every compiletf
// once per call site (36.8.2) before cbEndOfCompile (36.10.2).
talos_rt_status compileUserSystemTasks(VPIState &state) {
  std::vector<VPISystemCallSite> sites;
  talos_rt_status status =
      talos_rt_cached_vpi_system_call_sites(state.context, sites);
  if (status != TALOS_RT_OK)
    return status;
  auto fail = [&](std::string message, talos_rt_status failure) {
    setError(&state, message.c_str(), vpiError);
    setLastError(state.context, std::move(message));
    return failure;
  };
  TALOS_RT_TRY {
    std::vector<std::string_view> names(sites.size());
    for (size_t index = 0; index != sites.size(); ++index) {
      VPIFixedPropertyValue name{};
      if (talos_rt_cached_vpi_fixed_property(state.context, sites[index].cursor,
                                             vpiName, &name) != TALOS_RT_OK ||
          !name.stringData || !name.stringSize)
        return TALOS_RT_INVALID_DESIGN;
      // Fixed-property string lengths come from std::string_view::size().
      names[index] = {reinterpret_cast<const char *>(name.stringData),
                      static_cast<size_t>(name.stringSize)};
    }
    // The registrations of a name, at most two: a second one makes the name
    // ambiguous.
    auto lookup = [&](std::string_view name) {
      std::array<const VPISystemTf *, 2> matches{};
      size_t count = 0;
      for (uint64_t id : state.systemTfOrder)
        if (auto found = state.systemTfs.find(id);
            found != state.systemTfs.end() && found->second.name == name &&
            count != matches.size())
          matches[count++] = &found->second;
      return matches;
    };
    // 36.3.2: a registration under a built-in name shall override the
    // built-in. Slang keeps the built-in bound (tmp/slang-upstream/ISSUES.md
    // row 2), so say so for each one this design calls.
    std::vector<std::string_view> overridden;
    size_t userTaskCount = 0;
    for (size_t index = 0; index != sites.size(); ++index) {
      if (sites[index].userTaskSlot != UINT32_MAX) {
        ++userTaskCount;
        continue;
      }
      if (lookup(names[index])[0] &&
          std::find(overridden.begin(), overridden.end(), names[index]) ==
              overridden.end())
        overridden.push_back(names[index]);
    }
    for (std::string_view name : overridden)
      std::fprintf(stderr,
                   "warning: VPI registration of %.*s does not override the "
                   "built-in system task or function of that name; the "
                   "built-in runs\n",
                   static_cast<int>(name.size()), name.data());
    if (!userTaskCount)
      return TALOS_RT_OK;

    // 38.36.3: a cbUnresolvedSystf callback may register a name the source
    // uses but no startup routine registered.
    std::vector<std::string> unresolved;
    for (size_t index = 0; index != sites.size(); ++index)
      if (sites[index].userTaskSlot != UINT32_MAX && !lookup(names[index])[0] &&
          std::find(unresolved.begin(), unresolved.end(), names[index]) ==
              unresolved.end())
        unresolved.emplace_back(names[index]);
    for (std::string &name : unresolved) {
      status = dispatchUnresolvedSystf(state, name);
      if (status != TALOS_RT_OK)
        return status;
    }

    std::vector<VPIUserTaskSite> bound(userTaskCount);
    std::string failures;
    for (size_t index = 0; index != sites.size(); ++index) {
      const VPISystemCallSite &site = sites[index];
      if (site.userTaskSlot == UINT32_MAX)
        continue;
      if (site.userTaskSlot >= bound.size())
        return TALOS_RT_INVALID_DESIGN;
      auto [registration, another] = lookup(names[index]);
      const char *problem = nullptr;
      if (!registration)
        problem = "has no VPI registration";
      else if (another)
        problem = "has more than one VPI registration";
      else if (registration->type != vpiSysTask)
        problem = "is registered as a system function; calling one as a "
                  "task is not supported";
      if (problem) {
        std::string line = "user-defined system task ";
        line.append(names[index]);
        line += ' ';
        line += problem;
        if (failures.find(line) == std::string::npos) {
          if (!failures.empty())
            failures += '\n';
          failures += line;
        }
        continue;
      }
      bound[site.userTaskSlot] = {registration, site.cursor, site.isStatement,
                                  nullptr};
    }
    if (!failures.empty())
      return fail(std::move(failures), TALOS_RT_ARGUMENT_MISMATCH);
    std::vector<uint32_t> byCursor(bound.size());
    for (uint32_t slot = 0; slot != byCursor.size(); ++slot)
      byCursor[slot] = slot;
    std::sort(byCursor.begin(), byCursor.end(),
              [&](uint32_t lhs, uint32_t rhs) {
                return bound[lhs].cursor.offset < bound[rhs].cursor.offset;
              });
    state.userTasks = std::move(bound);
    state.userTasksByCursor = std::move(byCursor);
    // Their calltfs run when the design calls them, inside generated writers.
    if (!state.userTasks.empty()) {
      ContextMutexLock lock(state.context);
      talos_rt_vpi_applications_may_run_unlocked(state.context);
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(&state, "could not bind user-defined system tasks", vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    setError(&state, "could not bind user-defined system tasks", vpiInternal);
    return TALOS_RT_FATAL;
  }

  state.phase = VPIPhase::CompilingSystemTasks;
  for (uint32_t slot = 0; slot != state.userTasks.size(); ++slot) {
    status = invokeUserSystemTask(state, slot, /*compiling=*/true);
    if (status != TALOS_RT_OK)
      return status;
  }
  state.phase = VPIPhase::BeforeEndCompile;
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_end_compile(talos_rt_context *context) {
  // A failed startup leaves no state; the generated main goes on to report
  // its status.
  if (!context || !context->vpiState || context->vpiState != currentState())
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (state->phase != VPIPhase::BeforeEndCompile)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_status status = compileUserSystemTasks(*state);
  if (status != TALOS_RT_OK) {
    state->phase = VPIPhase::Ended;
    return status;
  }
  state->phase = VPIPhase::EndCompile;
  status = dispatchLifecycle(state, cbEndOfCompile);
  state->phase = VPIPhase::BeforeStartSimulation;
  return status;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_user_system_task(talos_rt_context *context, uint32_t slot) {
  VPIState *state = currentState();
  if (!context || !state || context->vpiState != state ||
      slot >= state->userTasks.size())
    return TALOS_RT_INVALID_DESIGN;
  ContextTransaction transaction(context);
  if (state->phase != VPIPhase::Running)
    return TALOS_RT_INVALID_LIFECYCLE;
  UnheldApplicationCall caller(context);
  return invokeUserSystemTask(*state, slot, /*compiling=*/false);
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_start_simulation(talos_rt_context *context) {
  if (!context || !context->vpiState || context->vpiState != currentState())
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (state->phase != VPIPhase::BeforeStartSimulation)
    return TALOS_RT_INVALID_ARGUMENT;
  state->phase = VPIPhase::StartSimulation;
  // IEEE 1800-2023 38.36.3: a run that $reset started ends the reset once the
  // initial values are in place, before any procedure runs.
  talos_rt_status status = TALOS_RT_OK;
  if (talos_rt_reset_count() > 0) {
    status = dispatchLifecycle(state, cbEndOfReset);
    // D.8: a zero or omitted stop_value enters interactive mode after the
    // reset, which a batch run leaves at once.
    if (talos_rt_reset_interactive())
      deliverInteractive(state);
  }
  talos_rt_status startStatus = dispatchLifecycle(state, cbStartOfSimulation);
  if (status == TALOS_RT_OK)
    status = startStatus;
  state->phase = VPIPhase::Running;
  return status;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_end_simulation(talos_rt_context *context) {
  if (!context || !context->vpiState || context->vpiState != currentState())
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (state->phase != VPIPhase::Running)
    return TALOS_RT_INVALID_ARGUMENT;
  state->phase = VPIPhase::EndSimulation;
#if TALOS_RT_VPI_SIGNALS
  // The end of the simulation is the last safe point for a signal that
  // arrived after the last time slot started (38.36.3); timers registered
  // there are refused, as in cbEndOfSimulation.
  talos_rt_status signalStatus = deliverPendingSignals(state);
#endif
  talos_rt_status status = dispatchLifecycle(state, cbEndOfSimulation);
#if TALOS_RT_VPI_SIGNALS
  if (signalStatus != TALOS_RT_OK)
    status = signalStatus;
#endif
  state->phase = VPIPhase::Ended;
  return status;
}

extern "C" TALOS_VPI_EXPORT void
talos_rt_v1_vpi_shutdown(talos_rt_context *context) {
  if (!context || !context->vpiState)
    return;
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (state->callbackDepth != 0) {
    setError(state, "VPI shutdown is not allowed from a VPI callback");
    return;
  }
  shutdownValueChangeCallbacks(state);
  if (state->runtimeObserverCallbacks != 0) {
    state->runtimeObserverCallbacks = 0;
    ContextMutexLock lock(context);
    talos_rt_aot_observation_demand_changed_unlocked(context, false);
  }
#if TALOS_RT_VPI_SIGNALS
  // Signals go back to the actions they had before VPI watched them.
  for (int signal = 1; signal <= 64; ++signal)
    while (state->signalWatches[signal].callbacks != 0)
      unwatchSignal(state, signal);
#endif
  context->vpiState = nullptr;
  context->preponedSlotHooks &= ~(kVPINextTimeSlotHook | kVPIHandoffSlotHook);
  context->nextVPITimeCallback.reset();
  context->nextVPISyncCallback.reset();
  clearActiveState(state);
  delete state;
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_handle_by_name(PLI_BYTE8 *name,
                                                         vpiHandle scope) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state || !name)
    return nullptr;
  __vpiHandle *base = nullptr;
  if (scope) {
    base = validate(scope);
    if (!base)
      return nullptr;
    if (!allowProtectedSource(base, "vpi_handle_by_name"))
      return nullptr;
  }
  std::string requested(name);
  if (requested == "$root" || requested == "\\$root ") {
    talos_rt_design_cursor_v1 root{};
    return talos_rt_cached_design_root(state->context, &root) == TALOS_RT_OK
               ? makeHandle(state, root)
               : nullptr;
  }
  bool absolute = requested.rfind("$root.", 0) == 0;
  if (absolute)
    requested.erase(0, 6);
  // IEEE 1800-2023 37.10 detail 6. A unit member's displayed full name
  // cannot be used for lookup, including relative lookup with a unit handle.
  if (talos::reflection::isVPICompilationUnitName(requested))
    return nullptr;
  uint32_t sourceType = 0;
  bool sourceClassDefinitionOrigin = false;
  std::string compatibilityName;
  if (scope && !absolute) {
    sourceType = static_cast<uint32_t>(vpiTypeForHandle(base));
    if (sourceType == vpiClassObj || sourceType == vpiClassVar ||
        sourceType == vpiFrame)
      return classPathByName(base, requested);
    sourceClassDefinitionOrigin = base->classDefinitionOrigin;
    std::string prefix;
    if (base->statement) {
      if (!statementScopeAllowsLookup(base))
        return nullptr;
      if (auto match =
              lookupStatementPath(state, base->cursor, true, requested)) {
        if (match->protectedParent) {
          setError(state, "hierarchical lookup crosses a protected VPI scope",
                   vpiError);
          return nullptr;
        }
        return makeRelatedHandle(base, match->cursor, match->type, true);
      }
      if (!fullNameForStatement(base, prefix))
        return nullptr;
    } else if (!nameFor(base, prefix)) {
      return nullptr;
    }
    if (talos::reflection::isVPICompilationUnitName(prefix))
      return nullptr;
    if (sourceType == vpiClassDefn || sourceType == vpiClassTypespec)
      return classPathByName(base, requested);
    if (prefix != "$root" && prefix != "\\$root ") {
      if (sourceType == vpiPackage) {
        if (prefix.size() < 2 ||
            prefix.compare(prefix.size() - 2, 2, "::") != 0)
          prefix.append("::");
        requested = prefix + requested;
      } else if (sourceType == vpiClassDefn) {
        compatibilityName = prefix + "." + requested;
        requested = prefix + "::" + requested;
      } else {
        requested = prefix + "." + requested;
      }
    }
  }
  talos_rt_design_cursor_v1 cursor{};
  std::string resolvedName = requested;
  size_t statementStart = std::string_view::npos;
  bool protectedParent = false;
  bool found =
      lookup(state, requested, cursor, &statementStart, &protectedParent);
  if (!found && !compatibilityName.empty()) {
    found = lookup(state, compatibilityName, cursor, &statementStart,
                   &protectedParent);
    if (found)
      resolvedName = compatibilityName;
  }
  if (!found && (!scope || absolute) &&
      (requested.size() < 2 ||
       requested.compare(requested.size() - 2, 2, "::") != 0)) {
    found = lookup(state, requested + "::", cursor, &statementStart,
                   &protectedParent);
    if (found)
      resolvedName = requested + "::";
  }
  if (!found) {
    if (protectedNameIntermediate(state, requested) ||
        (!compatibilityName.empty() &&
         protectedNameIntermediate(state, compatibilityName)))
      return nullptr;
    // A class variable's value supplies the receiver for the remainder of a
    // hierarchical name (37.33 detail 9). The prefix uses the ordinary index;
    // member ownership is resolved through the specialization's relations.
    for (size_t split = requested.rfind('.'); split != std::string::npos;
         split = split == 0 ? std::string::npos
                            : requested.rfind('.', split - 1)) {
      talos_rt_design_cursor_v1 prefix{};
      uint32_t prefixType = 0;
      std::string prefixName = requested.substr(0, split);
      vpiHandle prefixHandle = nullptr;
      if (designLookupByName(state, prefixName, prefix) &&
          talos_rt_cached_vpi_type(state->context, prefix, &prefixType) ==
              TALOS_RT_OK &&
          prefixType == vpiClassVar)
        prefixHandle = makeHandle(state, prefix, prefixType, false,
                                  sourceClassDefinitionOrigin);
      else if (!prefixName.empty() && prefixName.back() == ']')
        prefixHandle = handleSyntheticSelectionByName(
            state, prefixName, sourceClassDefinitionOrigin);
      if (!prefixHandle)
        continue;
      __vpiHandle *prefixObject =
          prefixHandle ? findHandle(prefixHandle) : nullptr;
      vpiHandle member =
          prefixObject && vpiTypeForHandle(prefixObject) == vpiClassVar &&
                  allowProtectedSource(prefixObject, "class lookup")
              ? classPathByName(prefixObject,
                                std::string_view(requested).substr(split + 1))
              : nullptr;
      state->handles.erase(reinterpret_cast<uintptr_t>(prefixHandle));
      if (member)
        return member;
    }
    // A selection that the named object refuses, such as an element of a
    // dynamic array, reports why; any other failure is a name not found.
    state->errorLevel = 0;
    if (vpiHandle indexed = handleSyntheticSelectionByName(
            state, requested, sourceClassDefinitionOrigin))
      return indexed;
    if (!compatibilityName.empty())
      if (vpiHandle indexed = handleSyntheticSelectionByName(
              state, compatibilityName, sourceClassDefinitionOrigin))
        return indexed;
    if (state->errorLevel == 0)
      setError(state, "hierarchical VPI name was not found", vpiNotice);
    return nullptr;
  }
  if (protectedParent) {
    setError(state, "hierarchical lookup crosses a protected VPI scope",
             vpiError);
    return nullptr;
  }
  // The statement walk already checked its own intermediate components.
  if (protectedNameIntermediate(state, resolvedName, statementStart))
    return nullptr;
  if (statementStart != std::string_view::npos) {
    uint32_t type = 0;
    if (talos_rt_cached_vpi_type(state->context, cursor, &type) != TALOS_RT_OK)
      return nullptr;
    return base && !absolute ? makeRelatedHandle(base, cursor, type, true)
                             : makeHandle(state, cursor, type, true);
  }
  talos_rt_design_info_v1 info{};
  uint32_t exactType = 0;
  if (talos_rt_cached_design_info(state->context, cursor, &info) !=
          TALOS_RT_OK ||
      talos_rt_cached_vpi_type(state->context, cursor, &exactType) !=
          TALOS_RT_OK ||
      exactType == 0 ||
      (info.capabilities & TALOS_RT_DESIGN_CAP_INTERNAL) != 0) {
    setError(state, "hierarchical name does not identify a VPI object",
             vpiNotice);
    return nullptr;
  }
  if (base && !absolute)
    return makeRelatedHandle(base, cursor, exactType);
  return makeHandle(state, cursor, exactType, false,
                    talos::runtime::hasClassDefinitionValueOrigin(
                        sourceType, sourceClassDefinitionOrigin, exactType));
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_handle(PLI_INT32 type,
                                                 vpiHandle reference) {
  VPICallScope vpiCallScope;
  // IEEE 1800-2023 37.42 detail 3: the call that invoked the application.
  if (!reference && type == vpiSysTfCall) {
    auto *state = requireState();
    if (!state || state->activeUserTask >= state->userTasks.size())
      return nullptr;
    const VPIUserTaskSite &site = state->userTasks[state->activeUserTask];
    vpiHandle result =
        makeHandle(state, site.cursor, vpiSysTaskCall, site.isStatement);
    if (auto *handle = findHandle(result)) {
      ContextMutexLock lock(state->context);
      handle->expressionFrameActivation =
          topFrame(state, state->context->activeLogicalProcessToken);
    }
    return result;
  }
  // IEEE 1800-2023 37.43 detail 4: the innermost executing activation.
  if (!reference && type == vpiFrame) {
    auto *state = requireState();
    if (!state)
      return nullptr;
    ContextMutexLock lock(state->context);
    return makeFrameHandle(
        state, topFrame(state, state->context->activeLogicalProcessToken));
  }
  __vpiHandle *handle = findHandle(reference);
  if (!handle)
    return nullptr;
  if (handle->kind == VPIHandleKind::Iterator) {
    if (type != vpiUse)
      return nullptr;
    return makeUseHandle(handle);
  }
  if (handle->kind == VPIHandleKind::TimeQueue)
    return nullptr;
  if (handle->kind == VPIHandleKind::InterModPath)
    return nullptr;
  if (handle->kind != VPIHandleKind::Object) {
    setError(handle->owner, "wrong-kind VPI handle");
    return nullptr;
  }
  if (!allowProtectedSource(handle, "vpi_handle"))
    return nullptr;
  uint32_t sourceType = handle->exactVpiType;
  if (sourceType == 0 &&
      talos_rt_cached_vpi_type(handle->owner->context, handle->cursor,
                               &sourceType) != TALOS_RT_OK)
    return nullptr;
  // IEEE 1800-2023 37.42 detail 5: a user-defined call's registration.
  if (type == vpiUserSystf && sourceType == vpiSysTaskCall)
    if (const auto *site = userTaskForHandle(handle))
      return makeSystemTfHandle(handle->owner, site->registration->id);
  if (handle->form == VPIObjectForm::ContAssignBit) {
    if (type == vpiParent)
      return makeRelatedHandle(handle, handle->cursor, vpiContAssign, true);
    return nullptr;
  }
  if ((type == vpiLeftRange || type == vpiRightRange) &&
      (handle->liveArrayRange || ((handle->form == VPIObjectForm::Design ||
                                   handle->form == VPIObjectForm::Indexed) &&
                                  sourceType == vpiRegArray))) {
    talos_rt_design_cursor_v1 semantic{};
    talos_rt_design_semantic_type_info_v1 info{};
    const bool typed = semanticCursorFor(handle, semantic) &&
                       semanticTypeInfo(handle, semantic, info);
    const bool interfaces =
        typed && isVirtualInterfaceSequence(handle, semantic);
    // IEEE 1800-2023 37.17 detail 6 and 37.22: the leftmost range of a
    // dynamic array or queue follows its current size, an associative array's
    // is always empty, and an empty range has no bounds. The storage of these
    // arrays holds a container reference whose packed range is not theirs.
    if (typed && info.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY)
      return nullptr;
    if (typed && (handle->liveArrayRange || interfaces ||
                  info.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
                  info.kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE)) {
      if (interfaces && !handle->liveArrayRange) {
        std::vector<std::vector<VPISelectionStep>> selections;
        if (!collectInterfaceArraySelections(handle, selections) ||
            selections.empty())
          return nullptr;
      }
      int64_t left = 0, right = 0;
      uint64_t count = 0;
      bool available =
          handle->liveArrayRange
              ? liveArrayRangeBounds(handle, left, right, count)
              : liveArrayExtent(handle, semantic, left, right, count);
      if (!available || !count)
        return nullptr;
      return makeSemanticObjectHandle(
          handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
          semantic, type == vpiLeftRange ? 0 : 1, vpiConstant,
          type == vpiLeftRange ? left : right);
    }
  }
  if (handle->form == VPIObjectForm::Design && sourceType == vpiFunction &&
      (type == vpiLeftRange || type == vpiRightRange)) {
    __vpiHandle variable;
    talos_rt_design_cursor_v1 semantic{};
    talos_rt_design_semantic_type_info_v1 info{};
    if (!functionReturnVariable(handle, variable) ||
        !semanticCursorFor(&variable, semantic) ||
        !semanticTypeInfo(&variable, semantic, info) ||
        !isDimensionForVPIObject(variable.exactVpiType, info.kind,
                                 info.flags) ||
        (info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) == 0 ||
        isEmptyDimension(info.kind))
      return nullptr;
    return makeSemanticObjectHandle(
        handle->owner, VPIObjectForm::IntegralConstant, variable.cursor,
        semantic, type == vpiLeftRange ? 0 : 1, vpiConstant,
        type == vpiLeftRange ? info.range_left : info.range_right);
  }
  if (rejectUnavailableInheritanceRelation(handle, type, false))
    return nullptr;
  if ((type == vpiTypespec || type == vpiExpr) &&
      isUnresolvedTypeAlias(handle)) {
    setError(handle->owner,
             "unresolved typedef has no effective type or parameter default",
             vpiNotice);
    return nullptr;
  }
  if (type == vpiTypespec && rejectUnresolvedParameterQuery(handle))
    return nullptr;
  if (type == vpiTypespec && handle->form == VPIObjectForm::Design) {
    VPIExpressionInfo expression{};
    if (talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                       &expression) == TALOS_RT_OK &&
        expression.sourceOnly) {
      setError(handle->owner, "source expression has no elaborated result type",
               vpiNotice);
      return nullptr;
    }
  }
  if (type == vpiExpr && handle->form == VPIObjectForm::Design &&
      (sourceType == vpiParameter || sourceType == vpiTypeParameter)) {
    talos_rt_design_info_v1 info{};
    if (!infoFor(handle, info))
      return nullptr;
    if ((info.capabilities &
         TALOS_RT_DESIGN_CAP_UNAVAILABLE_PARAMETER_DEFAULT) != 0) {
      setError(handle->owner, "original parameter default form is unavailable",
               vpiNotice);
      return nullptr;
    }
  }
  if (((type == vpiExpr && sourceType == vpiTypeParameter) ||
       (type == vpiRhs && sourceType == vpiParamAssign)) &&
      handle->form == VPIObjectForm::Design) {
    VPITypeDefaultInfo original{};
    auto status = talos_rt_cached_vpi_type_default(handle->owner->context,
                                                   handle->cursor, &original);
    if (status == TALOS_RT_OK)
      return makeTypespecHandle(handle->owner, handle->cursor,
                                original.semantic, true, false, true);
    if (status != TALOS_RT_EOF)
      return nullptr;
  }
  if (handle->form == VPIObjectForm::Frame) {
    ContextMutexLock lock(handle->owner->context);
    const auto found = handle->owner->frames.find(handle->frameActivation);
    if (found == handle->owner->frames.end())
      return nullptr;
    const auto &frame = found->second;
    if (type == vpiParent)
      return makeFrameHandle(handle->owner, frame.parent);
    if (type == vpiThread)
      return frame.logicalProcess
                 ? makeThreadHandle(handle->owner, frame.logicalProcess)
                 : nullptr;
    if (type == vpiOrigin || type == vpiStmt) {
      if (type == vpiStmt && frame.statementUnavailable) {
        setError(handle->owner, "current source statement is unavailable",
                 vpiNotice);
        return nullptr;
      }
      const auto cursor = type == vpiOrigin ? frame.origin : frame.statement;
      if (!cursor.offset)
        return nullptr;
      uint32_t exact = 0;
      if (talos_rt_cached_vpi_type(handle->owner->context, cursor, &exact) !=
          TALOS_RT_OK) {
        setError(handle->owner, "invalid VPI frame source metadata",
                 vpiInternal);
        return nullptr;
      }
      auto result = makeHandle(handle->owner, cursor, exact,
                               type == vpiStmt || frame.originIsStatement);
      if (type == vpiStmt)
        if (auto *statement = findHandle(result))
          statement->expressionFrameActivation = frame.id;
      return result;
    }
    return nullptr;
  }
  if (handle->form == VPIObjectForm::Thread) {
    if (type == vpiParent)
      return threadParent(handle);
    if (type == vpiOrigin) {
      uint64_t codeUnit = UINT64_MAX;
      auto status = talos_rt_logical_process_origin(
          handle->owner->context, handle->logicalProcess, &codeUnit);
      if (status != TALOS_RT_OK) {
        setError(handle->owner, "VPI thread activation lookup failed",
                 status == TALOS_RT_OUT_OF_RESOURCES ? vpiSystem : vpiInternal);
        return nullptr;
      }
      talos_rt_design_cursor_v1 statement{};
      status = talos_rt_cached_vpi_thread_origin(handle->owner->context,
                                                 codeUnit, &statement);
      if (status == TALOS_RT_EOF) {
        setError(handle->owner, "VPI thread source statement is unavailable",
                 vpiNotice);
        return nullptr;
      }
      uint32_t statementType = 0;
      if (status != TALOS_RT_OK ||
          talos_rt_cached_vpi_type(handle->owner->context, statement,
                                   &statementType) != TALOS_RT_OK) {
        setError(handle->owner, "VPI thread source statement lookup failed",
                 vpiInternal);
        return nullptr;
      }
      // The source statement is immutable elaboration inventory. Its lexical
      // owner and lifetime are independent of this dynamic thread activation.
      return makeHandle(handle->owner, statement, statementType, true);
    }
    if (type == vpiFrame) {
      ContextMutexLock lock(handle->owner->context);
      return makeFrameHandle(handle->owner,
                             topFrame(handle->owner, handle->logicalProcess));
    }
    return nullptr;
  }
  if (sourceType == vpiClassVar && type == vpiClassObj)
    return makeClassObjectHandle(handle);
  if (handle->form == VPIObjectForm::SnapshotValue) {
    const auto *relation = talos::reflection::findVPITraversal(
        sourceType, type, talos::reflection::VPITraversalMode::Handle);
    if (relation && (type == vpiLeftRange || type == vpiRightRange)) {
      int64_t bound = 0;
      if (handle->snapshot->array) {
        if (handle->snapshot->associative || handle->snapshot->children.empty())
          return nullptr;
        bound = type == vpiLeftRange ? handle->snapshot->arrayLeft
                                     : handle->snapshot->arrayRight;
      } else {
        talos_rt_design_semantic_type_info_v1 info{};
        if (!semanticTypeInfo(handle, handle->snapshot->semantic, info) ||
            !(info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE))
          return nullptr;
        bound = type == vpiLeftRange ? info.range_left : info.range_right;
      }
      return makeSemanticObjectHandle(
          handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
          handle->snapshot->semantic, type == vpiLeftRange ? 0 : 1, vpiConstant,
          bound);
    }
    if (relation && type == vpiIndex && handle->snapshot->bitSelection)
      return makeSemanticObjectHandle(
          handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
          handle->snapshot->semantic, handle->snapshot->parentOrdinal,
          vpiConstant, handle->snapshot->bitIndex);
    if (relation && type == vpiIndex && handle->snapshot->parent &&
        handle->snapshot->parent->array) {
      const auto *parent = handle->snapshot->parent;
      if (handle->snapshot->indexExpression)
        return nullptr;
      if (parent->associative)
        return makeSnapshotHandle(
            handle->owner, handle->cursor,
            std::shared_ptr<const VPISnapshotValue>(
                handle->snapshot,
                parent->indices[handle->snapshot->parentOrdinal]));
      const int64_t index =
          parent->arrayLeft >= parent->arrayRight
              ? parent->arrayLeft -
                    static_cast<int64_t>(handle->snapshot->parentOrdinal)
              : parent->arrayLeft +
                    static_cast<int64_t>(handle->snapshot->parentOrdinal);
      return makeSemanticObjectHandle(
          handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
          parent->semantic, handle->snapshot->parentOrdinal, vpiConstant,
          index);
    }
    if (type == vpiParent) {
      const auto *parent = snapshotParentValue(handle, *handle->snapshot);
      if (parent && relation &&
          talos::reflection::vpiObjectSetContains(relation->targets,
                                                  parent->exactType))
        return makeSnapshotHandle(
            handle->owner, handle->cursor,
            std::shared_ptr<const VPISnapshotValue>(handle->snapshot, parent));
    }
    return type == vpiTypespec || type == vpiClassTypespec
               ? makeSemanticRelation(handle, type)
               : nullptr;
  }
  if (sourceType == vpiVirtualInterfaceVar && type == vpiActual)
    return virtualInterfaceActual(handle);
  if (sourceType == vpiClockingBlock && type == vpiActual &&
      handle->form == VPIObjectForm::Design) {
    VPIExpressionInfo reference{};
    if (talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                       &reference) == TALOS_RT_OK &&
        reference.sourceOnly) {
      talos_rt_design_cursor_v1 actual{};
      return readVirtualClockingActual(handle, actual)
                 ? makeHandle(handle->owner, actual, vpiClockingBlock)
                 : nullptr;
    }
  }
  if (handle->form == VPIObjectForm::ClassObject)
    return type == vpiClassTypespec ? classObjectTypespec(handle) : nullptr;
  if (handle->dynamicObject && type == vpiParent && sourceType == vpiConstraint)
    return makeReceiverHandle(handle);
  if (handle->form == VPIObjectForm::Indexed && type == vpiScope &&
      talos::reflection::findVPITraversal(
          sourceType, vpiScope, talos::reflection::VPITraversalMode::Handle)) {
    VPIClassMemberBinding member{};
    if (talos_rt_cached_vpi_class_member(handle->owner->context, handle->cursor,
                                         &member) == TALOS_RT_OK) {
      if (handle->dynamicObject)
        return makeReceiverHandle(handle);
      uint32_t ownerType = 0;
      if (talos_rt_cached_vpi_type(handle->owner->context, member.ownerScope,
                                   &ownerType) != TALOS_RT_OK)
        return nullptr;
      return makeRelatedHandle(handle, member.ownerScope, ownerType, false);
    }
  }
  // Class-variable type queries denote the declared specialization even
  // when the image also records a lexical typedef-use relation (37.32/37.33).
  // The semantic path retains the lexical exception for class definitions.
  if (sourceType == vpiClassVar &&
      (type == vpiTypespec || type == vpiClassTypespec))
    return makeSemanticRelation(handle, type);
  if (handle->form == VPIObjectForm::Indexed && type == vpiIndex) {
    const auto *edge = talos::reflection::findVPITraversal(
        sourceType, vpiIndex, talos::reflection::VPITraversalMode::Handle);
    if (!edge || !supportsIndexQuery(handle, sourceType))
      return nullptr;
    const VPISelectionStep &step = handle->selectionSteps.back();
    if (step.associativeKey)
      return makeSnapshotHandle(handle->owner, handle->cursor,
                                step.associativeKey->expression);
    return makeSemanticObjectHandle(
        handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
        step.semanticType, step.selectionOrdinal, vpiConstant, step.index);
  }
  if (handle->form == VPIObjectForm::Design && type == vpiIndex &&
      sourceType != vpiVarSelect && !isSourceSelection(handle)) {
    const auto *edge = talos::reflection::findVPITraversal(
        sourceType, vpiIndex, talos::reflection::VPITraversalMode::Handle);
    std::vector<VPISelectionStep> indices;
    if (!edge || !staticArrayMemberIndexSteps(handle, indices) ||
        indices.empty())
      return nullptr;
    const VPISelectionStep &step = indices.back();
    return makeSemanticObjectHandle(
        handle->owner, VPIObjectForm::IntegralConstant, handle->cursor, {},
        step.selectionOrdinal, vpiConstant, step.index);
  }
  if (handle->form == VPIObjectForm::Indexed && type == vpiParent) {
    const auto *edge = talos::reflection::findVPITraversal(
        sourceType, vpiParent, talos::reflection::VPITraversalMode::Handle);
    if (!edge || handle->selectionSteps.empty())
      return nullptr;
    if (handle->exactVpiType == vpiPortBit)
      return makeIndexedPrefix(handle, 0);
    return makeIndexedPrefix(handle, indexedParentPrefixCount(handle));
  }
  if (handle->form == VPIObjectForm::Design &&
      sourceType == vpiInterconnectNet && type == vpiParent) {
    VPIArrayMemberInfo member{};
    std::vector<VPISelectionStep> indices;
    if (talos_rt_cached_vpi_array_member(handle->owner->context, handle->cursor,
                                         &member) != TALOS_RT_OK ||
        !staticArrayMemberIndexSteps(handle, indices) || indices.empty())
      return nullptr;
    uint32_t rootType = 0;
    if (talos_rt_cached_vpi_type(handle->owner->context, member.array,
                                 &rootType) != TALOS_RT_OK)
      return nullptr;
    if (indices.size() == 1)
      return makeHandle(handle->owner, member.array, rootType);
    const auto *access = talos::reflection::findVPIIndexedAccess(rootType);
    if (!access || access->accessKind !=
                       talos::reflection::VPIIndexedAccessKind::RelationElement)
      return nullptr;
    TALOS_RT_TRY {
      std::vector<PLI_INT32> prefix;
      prefix.reserve(indices.size() - 1);
      for (size_t ordinal = 0; ordinal + 1 != indices.size(); ++ordinal) {
        const VPISelectionStep &step = indices[ordinal];
        if (step.index < INT32_MIN || step.index > INT32_MAX)
          return nullptr;
        prefix.push_back(static_cast<PLI_INT32>(step.index));
      }
      __vpiHandle root;
      root.owner = handle->owner;
      root.cursor = member.array;
      root.exactVpiType = rootType;
      root.selectionAccessKind = access->accessKind;
      root.protectedObject = handle->protectedObject;
      return handleRelationByIndices(
          &root, *access, static_cast<PLI_INT32>(prefix.size()), prefix.data());
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner,
               "could not allocate interconnect parent selection", vpiSystem);
      return nullptr;
    }
  }
  auto makeSimulatedNetHandle = [&](talos_rt_design_cursor_v1 target,
                                    uint32_t targetType) -> vpiHandle {
    if (handle->form == VPIObjectForm::Design)
      return makeHandle(
          handle->owner, target, targetType, false,
          talos::runtime::hasClassDefinitionValueOrigin(
              sourceType, handle->classDefinitionOrigin, targetType));
    if (handle->form != VPIObjectForm::Indexed ||
        handle->selectionSteps.empty())
      return nullptr;
    if (target.offset == handle->cursor.offset)
      return makeIndexedPrefix(handle, handle->selectionSteps.size());
    TALOS_RT_TRY {
      __vpiHandle source;
      source.owner = handle->owner;
      source.form = VPIObjectForm::Indexed;
      source.cursor = target;
      source.exactVpiType = targetType;
      source.protectedObject = handle->protectedObject;
      source.allocationScheme = handle->allocationScheme;
      source.classDefinitionOrigin = handle->classDefinitionOrigin;
      source.selectionRootType = targetType;
      const auto *access = talos::reflection::findVPIIndexedAccess(targetType);
      if (!access)
        return nullptr;
      source.selectionAccessKind = access->accessKind;
      if (!fixedProtectionFor(handle->owner, target, source.protectedObject))
        return nullptr;

      talos_rt_design_info_v1 selectedInfo{};
      if (!infoFor(handle, selectedInfo) || selectedInfo.bit_width == 0)
        return nullptr;
      const uint64_t desiredOffset = handle->selectionBitOffset;
      const uint64_t desiredWidth = selectedInfo.bit_width;
      std::vector<VPISelectionStep> steps;
      steps.reserve(handle->selectionSteps.size());
      uint64_t containingOffset = 0;
      while (true) {
        talos_rt_design_info_v1 rootInfo{};
        if (talos_rt_cached_design_info(handle->owner->context, target,
                                        &rootInfo) != TALOS_RT_OK ||
            rootInfo.type_offset == 0)
          return nullptr;
        talos_rt_design_cursor_v1 physical{
            steps.empty() ? rootInfo.type_offset
                          : steps.back().physicalType.offset};
        talos_rt_design_type_info_v1 typeInfo{};
        if (talos_rt_cached_design_type_info(handle->owner->context, physical,
                                             &typeInfo) != TALOS_RT_OK)
          return nullptr;
        bool isArray = typeInfo.kind == TALOS_RT_DESIGN_TYPE_ARRAY;
        bool packed = (typeInfo.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0;
        uint64_t childWidth = 1;
        if (isArray) {
          talos_rt_design_type_info_v1 element{};
          if (typeInfo.element_type.offset == 0 ||
              talos_rt_cached_design_type_info(handle->owner->context,
                                               typeInfo.element_type,
                                               &element) != TALOS_RT_OK ||
              element.bit_width == 0)
            return nullptr;
          childWidth = element.bit_width;
        } else if (!packed || typeInfo.bit_width <= 1) {
          return nullptr;
        }
        uint64_t distance =
            typeInfo.range_left >= typeInfo.range_right
                ? static_cast<uint64_t>(typeInfo.range_left) -
                      static_cast<uint64_t>(typeInfo.range_right)
                : static_cast<uint64_t>(typeInfo.range_right) -
                      static_cast<uint64_t>(typeInfo.range_left);
        if (distance == UINT64_MAX)
          return nullptr;
        uint64_t extent = distance + 1;
        if (desiredOffset < containingOffset ||
            desiredWidth > typeInfo.bit_width ||
            desiredOffset - containingOffset >
                typeInfo.bit_width - desiredWidth)
          return nullptr;
        uint64_t localOffset = desiredOffset - containingOffset;
        uint64_t storageOrdinal = localOffset / childWidth;
        if (storageOrdinal >= extent)
          return nullptr;
        uint64_t ordinal =
            packed ? extent - 1 - storageOrdinal : storageOrdinal;
        __int128 index =
            typeInfo.range_left <= typeInfo.range_right
                ? static_cast<__int128>(typeInfo.range_left) + ordinal
                : static_cast<__int128>(typeInfo.range_left) - ordinal;
        if (index < std::numeric_limits<int64_t>::min() ||
            index > std::numeric_limits<int64_t>::max() ||
            !appendIndexedSelection(&source, access->accessKind,
                                    static_cast<int64_t>(index), steps))
          return nullptr;
        containingOffset = steps.back().bitOffset;
        if (containingOffset == desiredOffset &&
            steps.back().bitWidth == desiredWidth)
          break;
        if (steps.back().bitWidth < desiredWidth ||
            desiredOffset < containingOffset ||
            desiredOffset - containingOffset >
                steps.back().bitWidth - desiredWidth)
          return nullptr;
      }
      source.selectionBitOffset = desiredOffset;
      return makeIndexedHandle(&source, targetType, access->accessKind,
                               std::move(steps));
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "could not copy simulated-net selection",
               vpiSystem);
      return nullptr;
    }
  };
  const auto *edge = talos::reflection::findVPITraversal(
      sourceType, static_cast<uint32_t>(type),
      talos::reflection::VPITraversalMode::Handle);
  if (edge && edge->automaticRelation ==
                  talos::reflection::VPIAutomaticRelation::EnclosingInstance) {
    // IEEE 1800-2023 37.10 details 2 and 3. Indexed handles start at
    // their declaration. Source selects reach it through their operands,
    // even when they are written in a different instance.
    const auto *context = handle->owner->context;
    talos_rt_design_cursor_v1 owner = handle->cursor;
    if (handle->form == VPIObjectForm::Design) {
      VPIExpressionInfo expression{};
      while (talos_rt_cached_vpi_expression(context, owner, &expression) ==
             TALOS_RT_OK) {
        uint32_t operandType = 0;
        if (talos_rt_cached_vpi_expression_operand(context, owner, 0, &owner,
                                                   &operandType) != TALOS_RT_OK)
          return nullptr;
      }
    }
    talos_rt_design_cursor_v1 declaration = owner;
    while (talos_rt_cached_design_parent(context, owner, &owner) ==
           TALOS_RT_OK) {
      uint32_t ownerType = 0;
      if (talos_rt_cached_vpi_type(context, owner, &ownerType) != TALOS_RT_OK)
        return nullptr;
      if (talos::reflection::vpiObjectSetContains(edge->targets, ownerType))
        return makeHandle(handle->owner, owner, ownerType);
    }
    if (type == vpiInstance) {
      // Package declarations have no physical instance ancestor. The
      // declaration records its lexical instance, including for selections.
      VPIRelationRange range{};
      uint32_t ownerType = 0;
      bool ownerIsStatement = false;
      if (sourceType == vpiInterconnectNet ||
          sourceType == vpiInterconnectArray) {
        VPIArrayMemberInfo member{};
        // Array projections reuse the outer declaration's instance relation.
        // Detect a cycle if a hand-authored image has recursive parents.
        uint64_t checkpoint = declaration.offset, distance = 1, traversed = 0;
        while (talos_rt_cached_vpi_array_member(context, declaration,
                                                &member) == TALOS_RT_OK) {
          declaration = member.array;
          if (declaration.offset == checkpoint)
            return nullptr;
          if (++traversed == distance) {
            checkpoint = declaration.offset;
            distance *= 2;
            traversed = 0;
          }
        }
      }
      if (talos_rt_cached_vpi_relation_range(context, declaration, vpiInstance,
                                             false, &range) == TALOS_RT_OK &&
          talos_rt_cached_vpi_relation_target(context, range.first, &owner,
                                              &ownerType,
                                              &ownerIsStatement) == TALOS_RT_OK)
        return makeRelatedHandle(handle, owner, ownerType, ownerIsStatement);
    }
    return nullptr;
  }
  if (edge &&
      edge->automaticRelation ==
          talos::reflection::VPIAutomaticRelation::IndexedContainerLookup) {
    // IEEE 1800-2023 37.85. Only generated scopes that are indexed array
    // members have a containing array.
    VPIArrayMemberInfo member{};
    const auto *context = handle->owner->context;
    if (handle->form != VPIObjectForm::Design ||
        talos_rt_cached_vpi_array_member(context, handle->cursor, &member) !=
            TALOS_RT_OK ||
        !talos::reflection::vpiObjectSetContains(edge->targets,
                                                member.arrayType))
      return nullptr;
    return makeRelatedHandle(handle, member.array, member.arrayType, false);
  }
  if (type == vpiInstance && edge && handle->form == VPIObjectForm::Design &&
      talos::reflection::vpiObjectSetContains(
          talos::reflection::VPIObjectSetID::AssertionTargetObjects,
          sourceType)) {
    // IEEE 1800-2023 37.49. Reuse the directive's physical instance without
    // looking up a relation row. Root-owned directives can have an explicit
    // lexical package relation, which is resolved below.
    talos_rt_design_cursor_v1 instance{};
    uint32_t instanceKind = 0;
    if (talos_rt_cached_vpi_physical_assertion_instance(
            handle->owner->context, handle->cursor, sourceType, instance,
            instanceKind))
      return makeRelatedHandle(handle, instance, instanceKind);
  }
  VPIRelationRange range{};
  bool indexedSimNet =
      handle->form == VPIObjectForm::Indexed && type == vpiSimNet;
  // An indexed part of a variable shares its declaration's lexical owners.
  const bool indexedScope =
      handle->form == VPIObjectForm::Indexed && edge &&
      edge->automaticRelation ==
          talos::reflection::VPIAutomaticRelation::ParentScope;
  const bool subroutineInstance =
      type == vpiInstance && edge &&
      (sourceType == vpiTask || sourceType == vpiFunction);
  talos_rt_status relationStatus =
      !subroutineInstance && (handle->form == VPIObjectForm::Design ||
                              indexedSimNet || indexedScope)
          ? talos_rt_cached_vpi_relation_range(
                handle->owner->context, handle->cursor,
                static_cast<uint32_t>(type), false, &range)
          : TALOS_RT_EOF;
  if (relationStatus == TALOS_RT_OK) {
    talos_rt_design_cursor_v1 target{};
    uint32_t targetType = 0;
    bool targetIsStatement = false;
    if (talos_rt_cached_vpi_relation_target(handle->owner->context, range.first,
                                            &target, &targetType,
                                            &targetIsStatement) != TALOS_RT_OK)
      return nullptr;
    if (indexedSimNet) {
      if (targetIsStatement)
        return nullptr;
      return makeSimulatedNetHandle(target, targetType);
    }
    if (indexedScope &&
        !talos::reflection::vpiObjectSetContains(edge->targets, targetType))
      return nullptr;
    if (handle->dynamicObject && type == vpiScope &&
        targetType == vpiClassTypespec)
      return makeReceiverHandle(handle);
    return makeRelatedHandle(handle, target, targetType, targetIsStatement);
  }
  if (relationStatus != TALOS_RT_EOF)
    return nullptr;
  if (type == vpiInstance && edge && handle->form == VPIObjectForm::Design &&
      (sourceType == vpiClassDefn || sourceType == vpiTypeParameter ||
       subroutineInstance)) {
    talos_rt_design_cursor_v1 instance{};
    uint32_t instanceType = 0;
    auto status = talos_rt_cached_vpi_lexical_instance(
        handle->owner->context, handle->cursor, instance, instanceType);
    if (status == TALOS_RT_OK)
      return makeHandle(handle->owner, instance, instanceType);
    // Definition-member type parameters can use their physical instance.
    if (status != TALOS_RT_EOF || sourceType != vpiTypeParameter)
      return nullptr;
  }
  if (type == vpiSimNet &&
      (handle->form == VPIObjectForm::Design || indexedSimNet)) {
    uint32_t rootType = 0;
    const auto *edge = talos::reflection::findVPITraversal(
        sourceType, vpiSimNet, talos::reflection::VPITraversalMode::Handle);
    if (edge &&
        talos_rt_cached_vpi_type(handle->owner->context, handle->cursor,
                                 &rootType) == TALOS_RT_OK &&
        talos::reflection::vpiObjectSetContains(edge->targets, rootType))
      return makeSimulatedNetHandle(handle->cursor, rootType);
  }
  if ((type == vpiLeftRange || type == vpiRightRange) &&
      !isTypespecVPIKind(sourceType) &&
      (handle->form == VPIObjectForm::Design ||
       handle->form == VPIObjectForm::Indexed)) {
    const auto *edge = talos::reflection::findVPITraversal(
        sourceType, static_cast<uint32_t>(type),
        talos::reflection::VPITraversalMode::Handle);
    talos_rt_design_info_v1 info{};
    if (edge && infoFor(handle, info)) {
      if (sourceType == vpiParameter) {
        if ((info.capabilities &
             TALOS_RT_DESIGN_CAP_PARAMETER_EXPLICIT_RANGE) == 0)
          return nullptr;
        talos_rt_design_cursor_v1 semanticCursor{};
        talos_rt_design_semantic_type_info_v1 semanticInfo{};
        if (!semanticCursorFor(handle, semanticCursor) ||
            !semanticTypeInfo(handle, semanticCursor, semanticInfo) ||
            semanticInfo.kind != TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
            (semanticInfo.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) == 0)
          return nullptr;
        int64_t value = type == vpiLeftRange ? semanticInfo.range_left
                                             : semanticInfo.range_right;
        return makeSemanticObjectHandle(
            handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
            semanticCursor, type == vpiLeftRange ? 0 : 1, vpiConstant, value);
      }
      if (handle->form == VPIObjectForm::Design && sourceType == vpiIODecl) {
        talos_rt_design_cursor_v1 semanticCursor{};
        talos_rt_design_semantic_type_info_v1 semanticInfo{};
        if (!semanticCursorFor(handle, semanticCursor) ||
            !semanticTypeInfo(handle, semanticCursor, semanticInfo) ||
            !isDimensionForVPIObject(sourceType, semanticInfo.kind,
                                     semanticInfo.flags,
                                     handle->suppressSemanticDimension))
          return nullptr;
      }
      int64_t value = type == vpiLeftRange ? info.range_left : info.range_right;
      return makeSemanticObjectHandle(
          handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
          handle->semanticCursor, type == vpiLeftRange ? 0 : 1, vpiConstant,
          value);
    }
  }
  if (vpiHandle semantic = makeSemanticRelation(handle, type))
    return semantic;
  if (edge && edge->automaticRelation ==
                  talos::reflection::VPIAutomaticRelation::ParentScope) {
    // Static declarations and anchored code units carry lexical ownership in
    // relation records. Their physical owner only makes the image reachable.
    if (!handle->statement) {
      talos_rt_design_info_v1 info{};
      if (!infoFor(handle, info) ||
          info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
          (info.capabilities & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) != 0)
        return nullptr;
    }
    talos_rt_design_cursor_v1 parent{};
    uint32_t parentType = 0;
    bool parentIsStatement = false;
    talos_rt_status parentStatus =
        handle->statement
            ? talos_rt_cached_vpi_statement_enclosing_scope(
                  handle->owner->context, handle->cursor, &parent,
                  &parentIsStatement)
            : talos_rt_cached_design_parent(handle->owner->context,
                                            handle->cursor, &parent);
    if (parentStatus != TALOS_RT_OK ||
        talos_rt_cached_vpi_type(handle->owner->context, parent, &parentType) !=
            TALOS_RT_OK ||
        !talos::reflection::vpiObjectSetContains(edge->targets, parentType))
      return nullptr;
    return makeHandle(
        handle->owner, parent, parentType, parentIsStatement,
        talos::runtime::hasClassDefinitionValueOrigin(
            sourceType, handle->classDefinitionOrigin, parentType));
  }
  // A hierarchical spelling does not establish a VPI relation. Queries
  // without a generated edge or an explicit/semantic target return NULL.
  return nullptr;
}

static vpiHandle iterateTimingCheckArguments(__vpiHandle *check) {
  VPIState *state = check->owner;
  const auto *context = state->context;
  using namespace talos::reflection;
  auto flags = talos_rt_cached_vpi_timing_check_flags(context, check->cursor);
  if (!flags || (*flags & timingCheckArgumentsUnavailable))
    return nullptr;
  const auto &layout = *vpiTimingCheckLayout(*flags & timingCheckTypeMask);
  std::array<VPIRelationRange, 4> ranges{};
  size_t count = 0;
  auto append = [&](uint32_t selector, bool iterate) {
    VPIRelationRange range{};
    if (talos_rt_cached_vpi_relation_range(context, check->cursor, selector,
                                           iterate, &range) == TALOS_RT_OK)
      ranges[count++] = range;
  };
  // The setup prototype writes the data event first. The terminal handles
  // and limit expression are shared with their individually named relations.
  if (layout.data == 0)
    append(vpiTchkDataTerm, false);
  append(vpiTchkRefTerm, false);
  if (layout.data == 1)
    append(vpiTchkDataTerm, false);
  VPIRelationRange delay{};
  if (talos_rt_cached_vpi_relation_range(context, check->cursor, vpiDelay,
                                         false, &delay) == TALOS_RT_OK) {
    talos_rt_design_cursor_v1 target{};
    uint32_t kind = 0;
    bool statement = false;
    if (talos_rt_cached_vpi_relation_target(context, delay.first, &target,
                                            &kind, &statement) != TALOS_RT_OK)
      return nullptr;
    VPIExpressionInfo expression{};
    if (kind == vpiOperation &&
        talos_rt_cached_vpi_expression(context, target, &expression) ==
            TALOS_RT_OK &&
        expression.code == talos::reflection::vpiPathDelayListOperation) {
      if (talos_rt_cached_vpi_relation_range(context, target, vpiOperand, true,
                                             &delay) != TALOS_RT_OK)
        return nullptr;
    }
    ranges[count++] = delay;
  }
  append(vpiExpr, true);
  if (count == 0)
    return nullptr;
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = state;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = vpiExpr;
    iterator->relationIterator = true;
    iterator->relationRange = ranges.front();
    iterator->relationRanges.assign(ranges.begin(), ranges.begin() + count);
    copyUseRecipe(*iterator, *check);
    return keepHandle(state, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI timing-check argument iterator",
             vpiSystem);
    return nullptr;
  }
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_iterate(PLI_INT32 type,
                                                  vpiHandle reference) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return nullptr;
  if (reference) {
    __vpiHandle *path = findHandle(reference);
    if (!path)
      return nullptr;
    if (path->kind == VPIHandleKind::InterModPath) {
      if (type != vpiPorts)
        return nullptr;
      TALOS_RT_TRY {
        auto iterator = std::make_unique<__vpiHandle>();
        iterator->owner = state;
        iterator->kind = VPIHandleKind::Iterator;
        iterator->iteratorType = type;
        iterator->interModPathEndpoints = path->interModPathEndpoints;
        iterator->interModPathIterator = true;
        return keepHandle(state, std::move(iterator));
      }
      TALOS_RT_CATCH_ALL {
        setError(state, "could not allocate VPI intermodule-path iterator",
                 vpiSystem);
        return nullptr;
      }
    }
  }
  if (type == vpiCallback && !reference) {
    std::vector<talos_rt_design_cursor_v1> callbacks;
    TALOS_RT_TRY {
      callbacks.reserve(state->callbacks.size());
      for (uint64_t id : state->callbackOrder)
        if (state->callbacks.find(id) != state->callbacks.end())
          callbacks.push_back({id});
      std::vector<uint64_t> valueChanges;
      state->valueChanges.appendIDs(valueChanges);
      const size_t ordinaryCount = callbacks.size();
      for (uint64_t id : valueChanges)
        callbacks.push_back({id});
      if (callbacks.empty())
        return nullptr;
      auto iterator = std::make_unique<__vpiHandle>();
      iterator->owner = state;
      iterator->kind = VPIHandleKind::Iterator;
      iterator->iteratorType = type;
      iterator->items = std::move(callbacks);
      // The iterator's otherwise unused scalar splits its cold snapshot into
      // ordinary and pooled registrations, without expanding every item.
      iterator->integralValue = static_cast<int64_t>(ordinaryCount);
      iterator->callbackIterator = true;
      return keepHandle(state, std::move(iterator));
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not allocate VPI callback iterator", vpiSystem);
      return nullptr;
    }
  }
  if (type == vpiUserSystf && !reference) {
    std::vector<talos_rt_design_cursor_v1> systemTfs;
    TALOS_RT_TRY {
      systemTfs.reserve(state->systemTfs.size());
      for (uint64_t id : state->systemTfOrder)
        if (state->systemTfs.find(id) != state->systemTfs.end())
          systemTfs.push_back({id});
      if (systemTfs.empty())
        return nullptr;
      auto iterator = std::make_unique<__vpiHandle>();
      iterator->owner = state;
      iterator->kind = VPIHandleKind::Iterator;
      iterator->iteratorType = type;
      iterator->items = std::move(systemTfs);
      iterator->systemTfIterator = true;
      return keepHandle(state, std::move(iterator));
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not allocate VPI system task/function iterator",
               vpiSystem);
      return nullptr;
    }
  }
  if (type == vpiTimeQueue && !reference) {
    TALOS_RT_TRY {
      std::vector<uint64_t> times;
      {
        ContextMutexLock lock(state->context);
        talos_rt_status status = talos_rt_snapshot_future_time_queues_unlocked(
            state->context, times);
        if (status != TALOS_RT_OK) {
          setError(state,
                   status == TALOS_RT_OUT_OF_MEMORY
                       ? "could not allocate VPI time-queue snapshot"
                       : "could not inspect scheduler time queues",
                   status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
          return nullptr;
        }
        if ((state->phase == VPIPhase::StartSimulation ||
             state->phase == VPIPhase::Running) &&
            (state->context->vpiTimeCallbackActive ||
             talos_rt_current_time_queue_pending_unlocked(state->context)))
          times.insert(times.begin(), state->context->schedulerTime);
        for (const auto &[time, active, id] : state->timeCallbacks)
          times.push_back(time);
        std::sort(times.begin(), times.end());
        times.erase(std::unique(times.begin(), times.end()), times.end());
      }
      if (times.empty())
        return nullptr;
      auto iterator = std::make_unique<__vpiHandle>();
      iterator->owner = state;
      iterator->kind = VPIHandleKind::Iterator;
      iterator->iteratorType = type;
      iterator->timeQueueItems = std::move(times);
      iterator->timeQueueIterator = true;
      return keepHandle(state, std::move(iterator));
    }
    TALOS_RT_CATCH(const std::bad_alloc &) {
      setError(state, "could not allocate VPI time-queue iterator", vpiSystem);
      return nullptr;
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not create VPI time-queue iterator", vpiInternal);
      return nullptr;
    }
  }
  talos_rt_design_cursor_v1 parent{};
  uint32_t sourceType = 0;
  bool sourceStatement = false;
  bool sourceClassDefinitionOrigin = false;
  bool sourceDesign = true;
  __vpiHandle *referenceHandle = nullptr;
  if (reference) {
    __vpiHandle *handle = validate(reference);
    if (!handle)
      return nullptr;
    if (!allowProtectedSource(handle, "vpi_iterate"))
      return nullptr;
    if (handle->form == VPIObjectForm::Thread)
      return type == vpiThread ? threadChildren(handle) : nullptr;
    if (handle->form == VPIObjectForm::Frame) {
      return type == vpiAutomatics ? frameAutomatics(handle) : nullptr;
    }
    if (handle->form == VPIObjectForm::ClassObject &&
        type == vpiWaitingProcesses)
      return classWaitingProcesses(handle);
    if (handle->form == VPIObjectForm::ClassObject && type == vpiMessages)
      return classMessages(handle);
    if (handle->form == VPIObjectForm::SnapshotValue) {
      if (type == vpiRange)
        return makeSemanticIterator(handle, type);
      if (type == vpiBit && handle->snapshot->integral &&
          talos::reflection::findVPITraversal(
              handle->snapshot->exactType, vpiBit,
              talos::reflection::VPITraversalMode::Iterate)) {
        TALOS_RT_TRY {
          auto iterator = std::make_unique<__vpiHandle>();
          iterator->owner = state;
          iterator->kind = VPIHandleKind::Iterator;
          iterator->iteratorType = type;
          iterator->snapshotBitIterator = true;
          iterator->cursor = handle->cursor;
          iterator->snapshot = handle->snapshot;
          copyUseRecipe(*iterator, *handle);
          return keepHandle(state, std::move(iterator));
        }
        TALOS_RT_CATCH_ALL {
          setError(state, "could not allocate copied bit iterator", vpiSystem);
          return nullptr;
        }
      }
      if (type == vpiIndex && !handle->snapshot->indexExpression &&
          handle->snapshot->parent &&
          (handle->snapshot->bitSelection || handle->snapshot->parent->array) &&
          talos::reflection::findVPITraversal(
              handle->snapshot->exactType, vpiIndex,
              talos::reflection::VPITraversalMode::Iterate)) {
        TALOS_RT_TRY {
          auto iterator = std::make_unique<__vpiHandle>();
          iterator->owner = state;
          iterator->kind = VPIHandleKind::Iterator;
          iterator->iteratorType = type;
          iterator->semanticIterator = VPISemanticIteratorKind::Indices;
          iterator->cursor = handle->cursor;
          const auto *stop = snapshotParentValue(handle, *handle->snapshot);
          for (const auto *child = handle->snapshot.get(); child->parent;) {
            const auto *parent = child->parent;
            if (!child->bitSelection && !parent->array)
              break;
            VPISelectionStep step{};
            step.semanticType = parent->semantic;
            step.selectionOrdinal = child->parentOrdinal;
            if (parent->associative)
              step.snapshotIndex = parent->indices[child->parentOrdinal];
            else
              step.index = child->bitSelection ? child->bitIndex
                           : parent->arrayLeft >= parent->arrayRight
                               ? parent->arrayLeft -
                                     static_cast<int64_t>(child->parentOrdinal)
                               : parent->arrayLeft +
                                     static_cast<int64_t>(child->parentOrdinal);
            iterator->indexItems.push_back(step);
            if (parent == stop)
              break;
            child = parent;
          }
          copyUseRecipe(*iterator, *handle);
          return keepHandle(state, std::move(iterator));
        }
        TALOS_RT_CATCH_ALL {
          setError(state, "could not allocate copied variable indices",
                   vpiSystem);
          return nullptr;
        }
      }
      if (type == vpiOperand && handle->snapshot->opType)
        return snapshotChildren(handle, type);
      const auto *edge = talos::reflection::findVPITraversal(
          handle->snapshot->exactType, type,
          talos::reflection::VPITraversalMode::Iterate);
      if (handle->snapshot->variableView && edge &&
          ((type == vpiMember &&
            (handle->snapshot->exactType == vpiUnionVar ||
             handle->snapshot->exactType == vpiStructVar)) ||
           (handle->snapshot->array &&
            (type == vpiElement || type == vpiReg || type == vpiMemoryWord))))
        return snapshotChildren(handle, type);
      return nullptr;
    }
    if (rejectUnavailableInheritanceRelation(handle, type, true))
      return nullptr;
    referenceHandle = handle;
    parent = handle->cursor;
    sourceStatement = handle->statement;
    sourceClassDefinitionOrigin = handle->classDefinitionOrigin;
    sourceDesign = handle->form == VPIObjectForm::Design;
    if (handle->form == VPIObjectForm::ClassObject) {
      if (!talos::reflection::findVPITraversal(
              vpiClassObj, static_cast<uint32_t>(type),
              talos::reflection::VPITraversalMode::Iterate))
        return nullptr;
      // Direct builtins carry their semantic type instead of an executable
      // class descriptor. Their canonical typespec owns immutable inventory,
      // including mailbox type parameters. Legacy images may omit that index.
      if (handle->semanticCursor.offset) {
        auto status = talos_rt_cached_vpi_semantic_class_typespec(
            state->context, handle->semanticCursor, &parent);
        if (status == TALOS_RT_EOF)
          return nullptr;
        if (status != TALOS_RT_OK) {
          setError(state, "builtin class VPI typespec lookup failed",
                   vpiInternal);
          return nullptr;
        }
      }
      // The specialization owns the immutable member inventory. The iterator
      // retains a weak receiver recipe for automatic members only.
      sourceDesign = true;
    }
    sourceType = handle->exactVpiType;
    if (sourceType == 0 && talos_rt_cached_vpi_type(state->context, parent,
                                                    &sourceType) != TALOS_RT_OK)
      return nullptr;
    if (type == vpiPortInst &&
        (sourceType == vpiNetBit || sourceType == vpiRegBit)) {
      // 37.16 requires all connected ports/bits of the underlying object.
      // Returning just a source expression's owning port loses other uses
      // and cannot represent the corresponding bits of vector ports.
      setError(state, "selected port connectivity is not yet available",
               vpiNotice);
      return nullptr;
    }
    if (sourceType == vpiNamedEvent && type == vpiWaitingProcesses)
      return namedEventWaitingProcesses(handle);
    if (type == vpiIndex && sourceType != vpiVarSelect &&
        !isSourceSelection(handle) &&
        (handle->form == VPIObjectForm::Indexed ||
         handle->form == VPIObjectForm::Design)) {
      const auto *edge = talos::reflection::findVPITraversal(
          sourceType, vpiIndex, talos::reflection::VPITraversalMode::Iterate);
      if (!edge || !supportsIndexQuery(handle, sourceType))
        return nullptr;
      TALOS_RT_TRY {
        std::vector<VPISelectionStep> memberSteps;
        const std::vector<VPISelectionStep> *sourceSteps =
            &handle->selectionSteps;
        size_t first = 0;
        if (handle->form == VPIObjectForm::Design) {
          if (!staticArrayMemberIndexSteps(handle, memberSteps))
            return nullptr;
          sourceSteps = &memberSteps;
        } else {
          first = sourceType == vpiNetBit || sourceType == vpiRegBit
                      ? 0
                      : indexedParentPrefixCount(handle);
          for (size_t position = first; position != sourceSteps->size();
               ++position)
            if ((*sourceSteps)[position].memberSelection)
              first = position + 1;
        }
        auto iterator = std::make_unique<__vpiHandle>();
        iterator->owner = state;
        iterator->kind = VPIHandleKind::Iterator;
        iterator->iteratorType = type;
        iterator->semanticIterator = VPISemanticIteratorKind::Indices;
        iterator->cursor = handle->cursor;
        iterator->semanticCursor = handle->semanticCursor;
        iterator->exactVpiType = sourceType;
        iterator->indexItems.reserve(sourceSteps->size() - first);
        for (size_t index = sourceSteps->size(); index != first;)
          iterator->indexItems.push_back((*sourceSteps)[--index]);
        copyUseRecipe(*iterator, *handle);
        return keepHandle(state, std::move(iterator));
      }
      TALOS_RT_CATCH_ALL {
        setError(state, "could not allocate VPI index iterator", vpiSystem);
        return nullptr;
      }
    }
  } else if (talos_rt_cached_design_root(state->context, &parent) !=
             TALOS_RT_OK) {
    return nullptr;
  }
  if (reference && sourceDesign && sourceType == vpiTchk && type == vpiExpr)
    return iterateTimingCheckArguments(referenceHandle);
  const bool classSource =
      sourceType == vpiClassObj || sourceType == vpiClassTypespec;
  // A lexical typespec shares the declarations in its exact ClassDefn;
  // inherited source formals belong to the separate base type occurrence.
  const bool lexicalParameters =
      type == vpiParameter && sourceType == vpiClassTypespec &&
      referenceHandle &&
      (sourceInheritanceCapabilities(referenceHandle) &
       TALOS_RT_DESIGN_CAP_LEXICAL_CLASS_TYPESPEC);
  const bool classInventory =
      classSource && !lexicalParameters &&
      (type == vpiVariables || type == vpiMethods || type == vpiNamedEvent ||
       type == vpiNamedEventArray || type == vpiParameter || type == vpiReg ||
       type == vpiRegArray || type == vpiMemory);
  const bool interfaceInventory =
      type == vpiVirtualInterfaceVar &&
      talos::reflection::findVPITraversal(
          sourceType, vpiVirtualInterfaceVar,
          talos::reflection::VPITraversalMode::Iterate);
  if (reference && (classInventory || interfaceInventory)) {
    TALOS_RT_TRY {
      std::vector<VPIRelationRange> ranges;
      std::set<uint64_t> visited;
      bool foundVariableGroup = false;
      auto scope = parent;
      while (visited.insert(scope.offset).second) {
        bool isProtected = false;
        if (!fixedProtectionFor(state, scope, isProtected) || isProtected)
          break;
        VPIRelationRange range{};
        uint32_t memberSelector =
            type == vpiVirtualInterfaceVar ? vpiVariables : type;
        if (talos_rt_cached_vpi_relation_range(state->context, scope,
                                               memberSelector, true,
                                               &range) == TALOS_RT_OK) {
          if (type != vpiVirtualInterfaceVar)
            ranges.push_back(range);
          else {
            foundVariableGroup = true;
            for (uint64_t index = 0; index != range.count; ++index) {
              __vpiHandle member;
              member.owner = state;
              bool statement = false;
              if (talos_rt_cached_vpi_relation_target(
                      state->context, range.first + index, &member.cursor,
                      &member.exactVpiType, &statement) != TALOS_RT_OK)
                return nullptr;
              if (statement)
                continue;
              talos_rt_design_cursor_v1 semantic{};
              if (member.exactVpiType == vpiVirtualInterfaceVar ||
                  (member.exactVpiType == vpiArrayVar &&
                   semanticCursorFor(&member, semantic) &&
                   isVirtualInterfaceSequence(&member, semantic)))
                ranges.push_back({range.first + index, 1});
            }
          }
        }
        if (!classSource)
          break;
        VPIRelationRange base{};
        if (talos_rt_cached_vpi_relation_range(
                state->context, scope, vpiExtends, false, &base) != TALOS_RT_OK)
          break;
        uint32_t baseType = 0;
        bool statement = false;
        if (talos_rt_cached_vpi_relation_target(state->context, base.first,
                                                &scope, &baseType,
                                                &statement) != TALOS_RT_OK ||
            baseType != vpiClassTypespec || statement)
          return nullptr;
      }
      if (!ranges.empty()) {
        auto iterator = std::make_unique<__vpiHandle>();
        iterator->owner = state;
        iterator->kind = VPIHandleKind::Iterator;
        iterator->iteratorType = type;
        iterator->relationIterator = true;
        iterator->relationRange = ranges.front();
        iterator->relationRanges = std::move(ranges);
        copyUseRecipe(*iterator, *referenceHandle);
        iterator->classDefinitionOrigin = sourceClassDefinitionOrigin;
        return keepHandle(state, std::move(iterator));
      }
      if (classSource || !interfaceInventory || foundVariableGroup)
        return nullptr;
      // The variable index is optional in older valid images. Preserve the
      // direct selector and physical-child paths when it is absent.
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not allocate VPI declaration iterator", vpiSystem);
      return nullptr;
    }
  }
  if (reference &&
      (sourceType == vpiNet || sourceType == vpiBitNet ||
       sourceType == vpiNetBit) &&
      (type == vpiDriver || type == vpiLocalDriver || type == vpiLoad ||
       type == vpiLocalLoad)) {
    TALOS_RT_TRY {
      auto iterator = std::make_unique<__vpiHandle>();
      auto status = selectedNetConnections(referenceHandle, type,
                                           iterator->connectionItems);
      if (status == TALOS_RT_EOF)
        return nullptr;
      if (status != TALOS_RT_OK) {
        setError(state, "could not resolve selected net connections",
                 status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
        return nullptr;
      }
      iterator->owner = state;
      iterator->kind = VPIHandleKind::Iterator;
      iterator->iteratorType = type;
      iterator->connectionIterator = true;
      copyUseRecipe(*iterator, *referenceHandle);
      return keepHandle(state, std::move(iterator));
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not allocate net connection iterator", vpiSystem);
      return nullptr;
    }
  }
  if (reference && type == vpiUse &&
      (sourceDesign ||
       (referenceHandle->form == VPIObjectForm::Indexed &&
        (sourceType == vpiNetBit || sourceType == vpiRegBit)))) {
    TALOS_RT_TRY {
      std::vector<VPIRelationRange> ranges;
      bool selected = isSourceSelection(referenceHandle) ||
                      referenceHandle->form == VPIObjectForm::Indexed;
      auto status = selected ? selectedUseRanges(referenceHandle, ranges)
                             : talos_rt_cached_vpi_expression_use_ranges(
                                   state->context, parent, ranges);
      if (status == TALOS_RT_OK) {
        auto iterator = std::make_unique<__vpiHandle>();
        iterator->owner = state;
        iterator->kind = VPIHandleKind::Iterator;
        iterator->iteratorType = type;
        iterator->relationIterator = true;
        iterator->relationRange = ranges.front();
        iterator->relationRanges = std::move(ranges);
        copyUseRecipe(*iterator, *referenceHandle);
        iterator->classDefinitionOrigin = sourceClassDefinitionOrigin;
        return keepHandle(state, std::move(iterator));
      }
      if (selected && status == TALOS_RT_EOF)
        return nullptr;
      if (status != TALOS_RT_EOF) {
        setError(state, "could not resolve expression uses",
                 status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
        return nullptr;
      }
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not allocate expression-use iterator", vpiSystem);
      return nullptr;
    }
  }
  VPIRelationRange range{};
  talos_rt_status relationStatus = TALOS_RT_EOF;
  // IEEE 1800-2023 37.10 and 37.20: vpiMemory returns array variables.
  // Reuse the existing inventory for packages (including $unit), interfaces,
  // and programs that have no explicit vpiMemory group.
  const bool projectMemoryInventory =
      type == vpiMemory &&
      talos::reflection::vpiObjectSetContains(
          talos::reflection::VPIObjectSetID::EarlyNonModuleMemoryInstances,
          sourceType);
  uint32_t storageSelector = static_cast<uint32_t>(type);
  bool relationElementSelector =
      reference &&
      relationElementSelectorForIteration(
          sourceType, static_cast<uint32_t>(type), storageSelector);
  if (reference && relationElementSelector) {
    __vpiHandle *source = referenceHandle;
    const auto *access = source ? talos::reflection::findVPIIndexedAccess(
                                      source->form == VPIObjectForm::Indexed
                                          ? source->selectionRootType
                                          : sourceType)
                                : nullptr;
    if (access && access->accessKind ==
                      talos::reflection::VPIIndexedAccessKind::RelationElement)
      if (vpiHandle semantic = makeSemanticIterator(source, type))
        return semantic;
  }
  if (!reference || sourceDesign) {
    bool projectedAttributes = reference && type == vpiAttribute &&
                               sourceType == vpiOperation &&
                               referenceHandle->matchOccurrence.offset;
    if (reference && (type == vpiMatchItem || projectedAttributes) &&
        referenceHandle->matchOccurrence.offset)
      parent = referenceHandle->matchOccurrence;
    relationStatus = talos_rt_cached_vpi_relation_range(
        state->context, parent,
        relationElementSelector ? storageSelector : static_cast<uint32_t>(type),
        true, &range);
    if (projectMemoryInventory && relationStatus == TALOS_RT_EOF)
      relationStatus = talos_rt_cached_vpi_relation_range(
          state->context, parent, vpiRegArray, true, &range);
    if (projectedAttributes && relationStatus == TALOS_RT_EOF) {
      parent = referenceHandle->cursor;
      relationStatus = talos_rt_cached_vpi_relation_range(
          state->context, parent, vpiAttribute, true, &range);
    }
  } else {
    __vpiHandle *source = referenceHandle;
    const auto *access =
        source
            ? talos::reflection::findVPIIndexedAccess(source->selectionRootType)
            : nullptr;
    if (source && source->form == VPIObjectForm::Indexed && access &&
        access->accessKind ==
            talos::reflection::VPIIndexedAccessKind::RelationElement &&
        relationElementSelector) {
      relationStatus = talos_rt_cached_vpi_relation_range(
          state->context, parent, storageSelector, true, &range);
      uint64_t remaining = source->info.bit_width;
      uint64_t prefix = source->selectionBitOffset;
      if (relationStatus == TALOS_RT_OK &&
          (remaining == 0 || prefix > range.count / remaining ||
           prefix * remaining > range.count ||
           remaining > range.count - prefix * remaining))
        relationStatus = TALOS_RT_INVALID_DESIGN;
      if (relationStatus == TALOS_RT_OK) {
        range.first += prefix * remaining;
        range.count = remaining;
      }
    }
  }
  if (relationStatus == TALOS_RT_OK) {
    TALOS_RT_TRY {
      auto iterator = std::make_unique<__vpiHandle>();
      iterator->owner = state;
      iterator->kind = VPIHandleKind::Iterator;
      iterator->iteratorType = type;
      iterator->relationIterator = true;
      iterator->relationRange = range;
      if (reference) {
        copyUseRecipe(*iterator, *referenceHandle);
        iterator->classDefinitionOrigin = sourceClassDefinitionOrigin;
      }
      return keepHandle(state, std::move(iterator));
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not allocate VPI relation iterator", vpiSystem);
      return nullptr;
    }
  }
  if (relationStatus != TALOS_RT_EOF)
    return nullptr;
  if (reference) {
    __vpiHandle *source = referenceHandle;
    if (!source)
      return nullptr;
    if (vpiHandle semantic = makeSemanticIterator(source, type))
      return semantic;
  }
  if (reference && sourceType == 0)
    return nullptr;
  const auto *edge = talos::reflection::findVPITraversal(
      sourceType, projectMemoryInventory ? vpiRegArray : type,
      talos::reflection::VPITraversalMode::Iterate);
  // Physical children implement only generated direct-child relations.
  // Cross-references (for example imports) require explicit targets even if
  // a physical child happens to have a compatible kind. NULL-root discovery
  // remains defined by the generated root target set.
  if (!edge || edge->statementContainment ||
      (reference && (!sourceDesign ||
                     edge->automaticRelation !=
                         talos::reflection::VPIAutomaticRelation::DirectChild)))
    return nullptr;
  talos_rt_design_cursor_v1 cursor{};
  talos_rt_status status =
      talos_rt_cached_design_child(state->context, parent, &cursor);
  if (status == TALOS_RT_OK)
    status = findMatchingDesignObject(state, cursor, edge->targets, &cursor);
  if (status != TALOS_RT_OK)
    return nullptr;
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = state;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = type;
    iterator->designIterator = true;
    iterator->requestedTargets = edge->targets;
    iterator->cursor = cursor;
    if (reference) {
      iterator->hasUse = true;
      iterator->useCursor = parent;
      iterator->useType = sourceType;
      iterator->useStatement = sourceStatement;
      iterator->useClassDefinitionOrigin = sourceClassDefinitionOrigin;
      iterator->classDefinitionOrigin = sourceClassDefinitionOrigin;
    }
    return keepHandle(state, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI iterator", vpiSystem);
    return nullptr;
  }
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_scan(vpiHandle opaque) {
  VPICallScope vpiCallScope;
  __vpiHandle *iterator = validate(opaque, VPIHandleKind::Iterator);
  if (!iterator)
    return nullptr;
  if (iterator->snapshotBitIterator) {
    if (iterator->next == iterator->snapshot->bitWidth) {
      iterator->owner->handles.erase(iterator->token);
      return nullptr;
    }
    uint64_t ordinal = iterator->next++;
    auto selected = iterator->snapshot;
    while (selected->array && !selected->children.empty()) {
      const uint64_t width = selected->children.front()->bitWidth;
      if (!width || ordinal / width >= selected->children.size()) {
        setError(iterator->owner, "invalid copied packed array width",
                 vpiInternal);
        iterator->owner->handles.erase(iterator->token);
        return nullptr;
      }
      const auto *child = selected->children[ordinal / width];
      ordinal %= width;
      selected = std::shared_ptr<const VPISnapshotValue>(selected, child);
    }
    if (!selected->bitSelection) {
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(iterator, selected->semantic, info))
        return nullptr;
      const bool ranged =
          (info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0;
      const int64_t left = ranged ? info.range_left : selected->bitWidth - 1;
      const int64_t right = ranged ? info.range_right : 0;
      const int64_t index = left >= right
                                ? left - static_cast<int64_t>(ordinal)
                                : left + static_cast<int64_t>(ordinal);
      selected = snapshotBitSelection(iterator, selected, index);
    }
    vpiHandle result =
        selected ? makeSnapshotHandle(iterator->owner, iterator->cursor,
                                      std::move(selected))
                 : nullptr;
    if (!result)
      iterator->owner->handles.erase(iterator->token);
    return result;
  }
  if (iterator->snapshotIterator) {
    if (iterator->next == iterator->snapshotItems.size()) {
      iterator->owner->handles.erase(iterator->token);
      return nullptr;
    }
    vpiHandle result =
        makeSnapshotHandle(iterator->owner, iterator->cursor,
                           iterator->snapshotItems[iterator->next++]);
    if (!result)
      iterator->owner->handles.erase(iterator->token);
    return result;
  }
  if (iterator->threadIterator) {
    while (iterator->next != iterator->threadItems.size()) {
      const uint64_t token = iterator->threadItems[iterator->next++];
      if (!threadIsLive(iterator->owner, token))
        continue;
      VPIState *state = iterator->owner;
      const uintptr_t iteratorToken = iterator->token;
      vpiHandle result = makeThreadHandle(state, token);
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    iterator->owner->handles.erase(iterator->token);
    return nullptr;
  }
  if (iterator->callbackIterator) {
    while (iterator->next != iterator->items.size()) {
      const bool valueChange =
          iterator->next >= static_cast<size_t>(iterator->integralValue);
      uint64_t id = iterator->items[iterator->next++].offset;
      if (valueChange ? iterator->owner->valueChanges.find(id) != nullptr
                      : iterator->owner->callbacks.find(id) !=
                            iterator->owner->callbacks.end()) {
        VPIState *state = iterator->owner;
        const uintptr_t iteratorToken = iterator->token;
        vpiHandle result = valueChange
                               ? makeValueChangeCallbackHandle(state, id, true)
                               : makeCallbackHandle(state, id, true);
        if (!result)
          state->handles.erase(iteratorToken);
        return result;
      }
    }
    iterator->owner->handles.erase(iterator->token);
    return nullptr;
  }
  if (iterator->systemTfIterator) {
    while (iterator->next != iterator->items.size()) {
      uint64_t id = iterator->items[iterator->next++].offset;
      if (iterator->owner->systemTfs.find(id) !=
          iterator->owner->systemTfs.end()) {
        VPIState *state = iterator->owner;
        const uintptr_t iteratorToken = iterator->token;
        vpiHandle result = makeSystemTfHandle(state, id);
        if (!result)
          state->handles.erase(iteratorToken);
        return result;
      }
    }
    iterator->owner->handles.erase(iterator->token);
    return nullptr;
  }
  if (iterator->interModPathIterator) {
    if (iterator->next == iterator->interModPathEndpoints.size()) {
      iterator->owner->handles.erase(iterator->token);
      return nullptr;
    }
    VPIState *state = iterator->owner;
    const uintptr_t iteratorToken = iterator->token;
    vpiHandle result = makeInterModPathEndpointHandle(
        state, iterator->interModPathEndpoints[iterator->next++]);
    if (!result)
      state->handles.erase(iteratorToken);
    return result;
  }
  if (iterator->timeQueueIterator) {
    if (iterator->next == iterator->timeQueueItems.size()) {
      iterator->owner->handles.erase(iterator->token);
      return nullptr;
    }
    VPIState *state = iterator->owner;
    const uintptr_t iteratorToken = iterator->token;
    vpiHandle result =
        makeTimeQueueHandle(state, iterator->timeQueueItems[iterator->next++]);
    if (!result)
      state->handles.erase(iteratorToken);
    return result;
  }
  if (iterator->semanticIterator != VPISemanticIteratorKind::None) {
    VPIState *state = iterator->owner;
    const uintptr_t iteratorToken = iterator->token;
    if (iterator->semanticIterator == VPISemanticIteratorKind::Indices) {
      if (iterator->next == iterator->indexItems.size()) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      const size_t reverseOrdinal = iterator->next++;
      const VPISelectionStep &step = iterator->indexItems[reverseOrdinal];
      vpiHandle result =
          step.associativeKey
              ? makeSnapshotHandle(state, iterator->cursor,
                                   step.associativeKey->expression)
          : step.snapshotIndex
              ? makeSnapshotHandle(state, iterator->cursor,
                                   std::shared_ptr<const VPISnapshotValue>(
                                       iterator->snapshot, step.snapshotIndex))
              : makeSemanticObjectHandle(state, VPIObjectForm::IntegralConstant,
                                         iterator->cursor, step.semanticType,
                                         step.selectionOrdinal, vpiConstant,
                                         step.index);
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    if (iterator->semanticIterator == VPISemanticIteratorKind::Ranges) {
      if (iterator->semanticCursor.offset == 0) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(iterator, iterator->semanticCursor, info) ||
          !isDimensionForVPIObject(iterator->exactVpiType, info.kind,
                                   info.flags,
                                   iterator->suppressSemanticDimension)) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      talos_rt_design_cursor_v1 current = iterator->semanticCursor;
      talos_rt_design_cursor_v1 element{};
      if (semanticElement(iterator, current, element)) {
        talos_rt_design_semantic_type_info_v1 elementInfo{};
        if (talos_rt_cached_design_semantic_type_info(
                state->context, element, &elementInfo) == TALOS_RT_OK &&
            isDimensionForVPIObject(iterator->exactVpiType, elementInfo.kind,
                                    elementInfo.flags))
          iterator->semanticCursor = element;
        else
          iterator->semanticCursor = {};
      } else {
        iterator->semanticCursor = {};
      }
      vpiHandle result = nullptr;
      bool liveRange = false;
      // IEEE 1800-2023 37.22 detail 1: an array variable's leftmost dynamic
      // or queue range is [0:n-1] for its current size; associative ranges
      // and ranges obtained from a typespec are empty. A deeper dynamic or
      // queue range has no single size (each element sizes it separately),
      // and Talos reports it empty too.
      if (iterator->next++ == 0 && iterator->useType == vpiRegArray) {
        talos_rt_design_semantic_type_info_v1 dimension{};
        if (semanticTypeInfo(iterator, current, dimension) &&
            (dimension.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
             dimension.kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE)) {
          liveRange = true;
          vpiHandle use = makeUseHandle(iterator);
          if (auto *source = findHandle(use))
            result = makeLiveArrayRange(source, current);
          state->handles.erase(reinterpret_cast<uintptr_t>(use));
        }
      }
      if (!liveRange)
        result =
            makeSemanticObjectHandle(state, VPIObjectForm::Range,
                                     iterator->cursor, current, 0, vpiRange);
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    if (iterator->semanticIterator ==
        VPISemanticIteratorKind::LiveInterfaceElements) {
      if (iterator->next == iterator->liveArraySelections.size()) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      vpiHandle use = makeUseHandle(iterator);
      __vpiHandle *source = findHandle(use);
      vpiHandle result =
          source ? makeInterfaceSelectionHandle(
                       source,
                       source->form == VPIObjectForm::Indexed
                           ? source->selectionRootType
                           : static_cast<uint32_t>(vpiTypeForHandle(source)),
                       iterator->liveArraySelections[iterator->next++])
                 : nullptr;
      state->handles.erase(reinterpret_cast<uintptr_t>(use));
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    if (iterator->semanticIterator == VPISemanticIteratorKind::FlatElements) {
      if (iterator->next == iterator->flatMemberCount) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      vpiHandle use = makeUseHandle(iterator);
      __vpiHandle *source = findHandle(use);
      VPIFixedArrayShape shape;
      vpiHandle result =
          source && flatIteratorShape(source, iterator->iteratorType, shape)
              ? makeFlatArrayElement(source, iterator->next++, shape)
              : nullptr;
      state->handles.erase(reinterpret_cast<uintptr_t>(use));
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    if (iterator->semanticIterator == VPISemanticIteratorKind::Elements) {
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(iterator, iterator->semanticCursor, info) ||
          (info.kind != TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY &&
           info.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY &&
           !((info.kind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
              info.kind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
              info.kind == TALOS_RT_DESIGN_SEMANTIC_REG) &&
             (info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0))) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      uint64_t ordinal = 0, extent = 0;
      if (!sourceIndexOrdinal(info.range_left, info.range_right,
                              info.range_left, ordinal, extent) ||
          iterator->next >= extent) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      const uint64_t position = iterator->next++;
      __int128 index = info.range_left >= info.range_right
                           ? static_cast<__int128>(info.range_left) - position
                           : static_cast<__int128>(info.range_left) + position;
      if (index < INT32_MIN || index > INT32_MAX) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      vpiHandle use = makeUseHandle(iterator);
      __vpiHandle *source = findHandle(use);
      PLI_INT32 selected = static_cast<PLI_INT32>(index);
      vpiHandle result = source ? handleByIndices(use, 1, &selected) : nullptr;
      if (source)
        state->handles.erase(source->token);
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    if (iterator->semanticIterator == VPISemanticIteratorKind::ObjectMembers) {
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(iterator, iterator->semanticCursor, info)) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      uint32_t edgeIndex = 0;
      talos_rt_design_semantic_type_edge_v1 edge{};
      do {
        if (iterator->next >= info.edge_count) {
          state->handles.erase(iteratorToken);
          return nullptr;
        }
        edgeIndex = static_cast<uint32_t>(iterator->next++);
        if (!semanticEdge(iterator, iterator->semanticCursor, edgeIndex,
                          edge)) {
          state->handles.erase(iteratorToken);
          return nullptr;
        }
        if (edge.role == TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER) {
          talos_rt_design_semantic_type_info_v1 child{};
          if (!semanticTypeInfo(iterator, edge.child, child)) {
            state->handles.erase(iteratorToken);
            return nullptr;
          }
          // A tagged void variant has a TypespecMember but contains no
          // variable. Its normalized i1 placeholder is never exposed as a
          // BitVar.
          if (child.kind == TALOS_RT_DESIGN_SEMANTIC_VOID)
            continue;
          break;
        }
      } while (true);
      vpiHandle use = makeUseHandle(iterator);
      __vpiHandle *source = findHandle(use);
      vpiHandle result =
          source ? handleByAggregateMember(source, edgeIndex) : nullptr;
      if (source)
        state->handles.erase(source->token);
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    talos_rt_design_semantic_type_info_v1 info{};
    if (!semanticTypeInfo(iterator, iterator->semanticCursor, info) ||
        iterator->next >= info.edge_count) {
      state->handles.erase(iteratorToken);
      return nullptr;
    }
    talos_rt_design_semantic_type_edge_v1 edge{};
    uint32_t edgeIndex = static_cast<uint32_t>(iterator->next++);
    if (!semanticEdge(iterator, iterator->semanticCursor, edgeIndex, edge) ||
        edge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER) {
      state->handles.erase(iteratorToken);
      return nullptr;
    }
    vpiHandle result = makeSemanticObjectHandle(
        state, VPIObjectForm::TypespecMember, iterator->cursor,
        iterator->semanticCursor, edgeIndex, vpiTypespecMember);
    if (!result)
      state->handles.erase(iteratorToken);
    return result;
  }
  if (iterator->localIterator) {
    VPIState *state = iterator->owner;
    if (iterator->next == iterator->localItems.size()) {
      state->handles.erase(iterator->token);
      return nullptr;
    }
    return makeFrameLocalHandle(state, iterator->frameActivation,
                                iterator->localItems[iterator->next++]);
  }
  if (iterator->connectionIterator) {
    if (iterator->next == iterator->connectionItems.size()) {
      iterator->owner->handles.erase(iterator->token);
      return nullptr;
    }
    const auto &target = iterator->connectionItems[iterator->next++];
    auto result = makeHandle(iterator->owner, target.cursor, target.kind,
                             target.statement);
    if (auto *object = findHandle(result)) {
      if (target.assignmentOffset != UINT64_MAX) {
        object->form = VPIObjectForm::ContAssignBit;
        object->assignmentOffset = target.assignmentOffset;
      }
    }
    return result;
  }
  if (iterator->relationIterator) {
    VPIState *state = iterator->owner;
    const uintptr_t iteratorToken = iterator->token;
    __vpiHandle source;
    source.owner = state;
    source.cursor = iterator->useCursor;
    source.exactVpiType = iterator->useType;
    source.classDefinitionOrigin = iterator->classDefinitionOrigin;
    source.dynamicObject = iterator->dynamicObject;
    source.dynamicIdentity = iterator->dynamicIdentity;
    source.frameActivation = iterator->frameActivation;
    source.localDeclarationID = iterator->localDeclarationID;
    source.expressionFrameActivation = iterator->expressionFrameActivation;
    for (;;) {
      if (iterator->flatMemberCursor.offset != 0) {
        vpiHandle array = makeRelatedHandle(&source, iterator->flatMemberCursor,
                                            iterator->flatMemberType, false);
        __vpiHandle *arrayHandle = findHandle(array);
        VPIFixedArrayShape shape;
        vpiHandle result = nullptr;
        if (arrayHandle && !iterator->liveArraySelections.empty())
          result = makeInterfaceSelectionHandle(
              arrayHandle, iterator->flatMemberType,
              iterator->liveArraySelections[iterator->flatMemberNext++]);
        else if (arrayHandle && fixedArrayShape(arrayHandle, shape))
          result = makeFlatArrayElement(arrayHandle, iterator->flatMemberNext++,
                                        shape);
        state->handles.erase(reinterpret_cast<uintptr_t>(array));
        if (iterator->flatMemberNext == iterator->flatMemberCount) {
          iterator->flatMemberCursor = {};
          iterator->liveArraySelections.clear();
        }
        if (!result)
          state->handles.erase(iteratorToken);
        return result;
      }
      if (iterator->next == iterator->relationRange.count) {
        if (++iterator->relationRangeIndex < iterator->relationRanges.size()) {
          iterator->relationRange =
              iterator->relationRanges[iterator->relationRangeIndex];
          iterator->next = 0;
          continue;
        }
        iterator->owner->handles.erase(iterator->token);
        return nullptr;
      }
      talos_rt_design_cursor_v1 target{};
      uint32_t targetType = 0;
      bool targetIsStatement = false;
      talos_rt_status status = talos_rt_cached_vpi_relation_target(
          iterator->owner->context,
          iterator->relationRange.first + iterator->next, &target, &targetType,
          &targetIsStatement);
      if (status != TALOS_RT_OK) {
        VPIState *state = iterator->owner;
        state->handles.erase(iterator->token);
        setError(state, "VPI relation target lookup failed", vpiInternal);
        return nullptr;
      }
      ++iterator->next;
      if (!iterator->relationRanges.empty() &&
          iterator->iteratorType == vpiMethods) {
        VPIClassMemberBinding member{};
        if (talos_rt_cached_vpi_class_member(iterator->owner->context, target,
                                             &member) == TALOS_RT_OK) {
          TALOS_RT_TRY {
            if (!iterator->seenClassMethods
                     .emplace(reinterpret_cast<const char *>(member.name),
                              member.nameSize)
                     .second)
              continue;
          }
          TALOS_RT_CATCH_ALL {
            VPIState *state = iterator->owner;
            state->handles.erase(iterator->token);
            setError(state, "could not track inherited VPI methods", vpiSystem);
            return nullptr;
          }
        }
      }
      vpiHandle result =
          makeRelatedHandle(&source, target, targetType, targetIsStatement);
      if (result && !iterator->relationRanges.empty() &&
          iterator->iteratorType == vpiVirtualInterfaceVar &&
          targetType == vpiArrayVar) {
        auto *array = findHandle(result);
        iterator->liveArraySelections.clear();
        bool hasShape = array && collectInterfaceArraySelections(
                                     array, iterator->liveArraySelections);
        state->handles.erase(reinterpret_cast<uintptr_t>(result));
        if (!hasShape) {
          state->handles.erase(iteratorToken);
          return nullptr;
        }
        if (iterator->liveArraySelections.empty())
          continue;
        iterator->flatMemberCursor = target;
        iterator->flatMemberType = targetType;
        iterator->flatMemberNext = 0;
        iterator->flatMemberCount = iterator->liveArraySelections.size();
        continue;
      }
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
  }
  if (iterator->designIterator) {
    if (iterator->cursor.offset == 0) {
      iterator->owner->handles.erase(iterator->token);
      return nullptr;
    }
    talos_rt_design_cursor_v1 current = iterator->cursor;
    talos_rt_design_cursor_v1 candidate{};
    talos_rt_status status = talos_rt_cached_design_sibling(
        iterator->owner->context, current, &candidate);
    if (status == TALOS_RT_OK)
      status = findMatchingDesignObject(iterator->owner, candidate,
                                        iterator->requestedTargets, &candidate);
    if (status == TALOS_RT_OK)
      iterator->cursor = candidate;
    else
      iterator->cursor = {};
    VPIState *state = iterator->owner;
    const uintptr_t iteratorToken = iterator->token;
    if (status != TALOS_RT_OK && status != TALOS_RT_EOF) {
      state->handles.erase(iteratorToken);
      setError(state, "VPI design iterator lookup failed", vpiInternal);
      return nullptr;
    }
    uint32_t targetType = 0;
    if (talos_rt_cached_vpi_type(state->context, current, &targetType) !=
        TALOS_RT_OK) {
      state->handles.erase(iteratorToken);
      setError(state, "VPI design iterator target type lookup failed",
               vpiInternal);
      return nullptr;
    }
    vpiHandle result = makeHandle(
        state, current, targetType, false,
        talos::runtime::hasClassDefinitionValueOrigin(
            iterator->useType, iterator->classDefinitionOrigin, targetType));
    if (!result)
      state->handles.erase(iteratorToken);
    return result;
  }
  if (iterator->next == iterator->items.size()) {
    iterator->owner->handles.erase(iterator->token);
    return nullptr;
  }
  VPIState *state = iterator->owner;
  const uintptr_t iteratorToken = iterator->token;
  vpiHandle result = makeHandle(state, iterator->items[iterator->next++]);
  if (!result)
    state->handles.erase(iteratorToken);
  return result;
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

// IEEE 1800-2023 Annex B, Table B.1, in byte order.
static constexpr std::string_view reservedKeywords[] = {
    "accept_on",
    "alias",
    "always",
    "always_comb",
    "always_ff",
    "always_latch",
    "and",
    "assert",
    "assign",
    "assume",
    "automatic",
    "before",
    "begin",
    "bind",
    "bins",
    "binsof",
    "bit",
    "break",
    "buf",
    "bufif0",
    "bufif1",
    "byte",
    "case",
    "casex",
    "casez",
    "cell",
    "chandle",
    "checker",
    "class",
    "clocking",
    "cmos",
    "config",
    "const",
    "constraint",
    "context",
    "continue",
    "cover",
    "covergroup",
    "coverpoint",
    "cross",
    "deassign",
    "default",
    "defparam",
    "design",
    "disable",
    "dist",
    "do",
    "edge",
    "else",
    "end",
    "endcase",
    "endchecker",
    "endclass",
    "endclocking",
    "endconfig",
    "endfunction",
    "endgenerate",
    "endgroup",
    "endinterface",
    "endmodule",
    "endpackage",
    "endprimitive",
    "endprogram",
    "endproperty",
    "endsequence",
    "endspecify",
    "endtable",
    "endtask",
    "enum",
    "event",
    "eventually",
    "expect",
    "export",
    "extends",
    "extern",
    "final",
    "first_match",
    "for",
    "force",
    "foreach",
    "forever",
    "fork",
    "forkjoin",
    "function",
    "generate",
    "genvar",
    "global",
    "highz0",
    "highz1",
    "if",
    "iff",
    "ifnone",
    "ignore_bins",
    "illegal_bins",
    "implements",
    "implies",
    "import",
    "incdir",
    "include",
    "initial",
    "inout",
    "input",
    "inside",
    "instance",
    "int",
    "integer",
    "interconnect",
    "interface",
    "intersect",
    "join",
    "join_any",
    "join_none",
    "large",
    "let",
    "liblist",
    "library",
    "local",
    "localparam",
    "logic",
    "longint",
    "macromodule",
    "matches",
    "medium",
    "modport",
    "module",
    "nand",
    "negedge",
    "nettype",
    "new",
    "nexttime",
    "nmos",
    "nor",
    "noshowcancelled",
    "not",
    "notif0",
    "notif1",
    "null",
    "or",
    "output",
    "package",
    "packed",
    "parameter",
    "pmos",
    "posedge",
    "primitive",
    "priority",
    "program",
    "property",
    "protected",
    "pull0",
    "pull1",
    "pulldown",
    "pullup",
    "pulsestyle_ondetect",
    "pulsestyle_onevent",
    "pure",
    "rand",
    "randc",
    "randcase",
    "randsequence",
    "rcmos",
    "real",
    "realtime",
    "ref",
    "reg",
    "reject_on",
    "release",
    "repeat",
    "restrict",
    "return",
    "rnmos",
    "rpmos",
    "rtran",
    "rtranif0",
    "rtranif1",
    "s_always",
    "s_eventually",
    "s_nexttime",
    "s_until",
    "s_until_with",
    "scalared",
    "sequence",
    "shortint",
    "shortreal",
    "showcancelled",
    "signed",
    "small",
    "soft",
    "solve",
    "specify",
    "specparam",
    "static",
    "string",
    "strong",
    "strong0",
    "strong1",
    "struct",
    "super",
    "supply0",
    "supply1",
    "sync_accept_on",
    "sync_reject_on",
    "table",
    "tagged",
    "task",
    "this",
    "throughout",
    "time",
    "timeprecision",
    "timeunit",
    "tran",
    "tranif0",
    "tranif1",
    "tri",
    "tri0",
    "tri1",
    "triand",
    "trior",
    "trireg",
    "type",
    "typedef",
    "union",
    "unique",
    "unique0",
    "unsigned",
    "until",
    "until_with",
    "untyped",
    "use",
    "uwire",
    "var",
    "vectored",
    "virtual",
    "void",
    "wait",
    "wait_order",
    "wand",
    "weak",
    "weak0",
    "weak1",
    "while",
    "wildcard",
    "wire",
    "with",
    "within",
    "wor",
    "xnor",
    "xor",
};
static_assert([] {
  for (size_t index = 1; index != std::size(reservedKeywords); ++index)
    if (!(reservedKeywords[index - 1] < reservedKeywords[index]))
      return false;
  return true;
}());

// IEEE 1800-2023 5.6 and 5.6.1: a simple identifier is a letter or underscore
// followed by letters, digits, $ and _; a keyword is not an identifier unless
// escaped (5.6.2). Any other declared name needs the escaped form, which ends
// in white space. Escaping every keyword of Table B.1 keeps the spelling an
// identifier under any `begin_keywords version (22.14).
static bool needsEscapedSpelling(std::string_view name) {
  auto start = [](char character) {
    return (character >= 'a' && character <= 'z') ||
           (character >= 'A' && character <= 'Z') || character == '_';
  };
  if (name.empty() || !start(name.front()))
    return true;
  for (char character : name.substr(1))
    if (!start(character) && !(character >= '0' && character <= '9') &&
        character != '$')
      return true;
  return std::binary_search(std::begin(reservedKeywords),
                            std::end(reservedKeywords), name);
}

// The decimal spelling of a known integral constant between 0 and 2^31 - 1.
// IEEE 1800-2023 5.7.1: an unsized decimal literal is a signed integer of at
// least 32 bits; Talos gives it exactly 32. With integerTyped, only a 32-bit
// signed constant is spelled so, keeping the literal's value and type. A
// temporal bound is a non-negative integer constant whose type does not
// matter (16.7, 16.9.2, 16.12.10, 16.12.11, 16.12.13).
static bool decimalConstantSpelling(const talos_rt_context *context,
                                    talos_rt_design_cursor_v1 cursor,
                                    bool integerTyped, std::string &result) {
  VPIFrozenValue value{};
  if (talos_rt_cached_vpi_frozen_value(context, cursor, &value) !=
          TALOS_RT_OK ||
      (value.kindAndFlags & talos::reflection::frozenValueKindMask) !=
          static_cast<uint32_t>(talos::reflection::FrozenValueKind::Packed) ||
      !value.bitWidth)
    return false;
  const uint64_t bytes = (value.bitWidth - 1) / 8 + 1;
  if (bytes > UINT64_MAX / 2 || value.payloadSize != bytes * 2)
    return false;
  if (integerTyped) {
    talos_rt_design_cursor_v1 semantic{};
    talos_rt_design_semantic_type_info_v1 info{};
    if (value.bitWidth != 32 ||
        talos_rt_cached_design_semantic_root(context, cursor, &semantic) !=
            TALOS_RT_OK ||
        talos_rt_cached_design_semantic_type_info(context, semantic, &info) !=
            TALOS_RT_OK ||
        !(info.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED))
      return false;
  }
  uint64_t number = 0;
  for (uint64_t byte = 0; byte != bytes; ++byte) {
    if (value.payload[bytes + byte])
      return false; // An unknown bit has no decimal spelling.
    if (!value.payload[byte])
      continue;
    if (byte >= 4)
      return false;
    number |= uint64_t{value.payload[byte]} << (8 * byte);
  }
  if (number > INT32_MAX)
    return false;
  result = std::to_string(number);
  return true;
}

// IEEE 1800-2023 37.59 detail 2: "Each operand and operator shall be
// separated by a single space character." Every decompiler below spells a
// list separator and a range or label colon with one space on each side.
static constexpr std::string_view decompileComma = " , ";
static constexpr std::string_view decompileColon = " : ";

static bool decompileSnapshotScalar(__vpiHandle *handle,
                                    const VPISnapshotValue &value,
                                    std::string &result) {
  if (value.isString) {
    result = "\"";
    for (unsigned char byte : value.string) {
      if (byte == '\\' || byte == '"') {
        result += '\\';
        result += static_cast<char>(byte);
      } else if (byte >= 32 && byte < 127) {
        result += static_cast<char>(byte);
      } else {
        result += '\\';
        result += static_cast<char>('0' + ((byte >> 6) & 7));
        result += static_cast<char>('0' + ((byte >> 3) & 7));
        result += static_cast<char>('0' + (byte & 7));
      }
    }
    result += '"';
    return true;
  }
  if (value.integral) {
    std::string bits;
    if (!formatRadixValue(bits, value.value, value.unknown, value.bitWidth,
                          1)) {
      setError(handle->owner, "could not decompile VPI message value",
               vpiSystem);
      return false;
    }
    talos_rt_design_semantic_type_info_v1 info{};
    if (!value.unsignedIndex && !semanticTypeInfo(handle, value.semantic, info))
      return false;
    result =
        std::to_string(value.bitWidth) +
        ((!value.bitSelection && (info.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED))
             ? "'sb"
             : "'b") +
        bits;
    return true;
  }
  if (value.constType == vpiRealConst) {
    double real = 0;
    if (value.bitWidth == 32) {
      const uint32_t bits = value.value[0];
      float shortReal = 0;
      std::memcpy(&shortReal, &bits, sizeof(shortReal));
      real = shortReal;
    } else {
      const uint64_t bits = value.value[0];
      std::memcpy(&real, &bits, sizeof(real));
    }
    if (!std::isfinite(real)) {
      setError(handle->owner, "non-finite real has no literal spelling",
               vpiNotice);
      return false;
    }
    char rendered[32]{};
    const int size = std::snprintf(rendered, sizeof(rendered), "%.17g", real);
    if (size < 0 || static_cast<size_t>(size) >= sizeof(rendered))
      return false;
    result.assign(rendered, static_cast<size_t>(size));
    if (result.find_first_of(".eE") == std::string::npos)
      result += ".0";
    return true;
  }
  setError(handle->owner, "class reference snapshot has no source expression",
           vpiNotice);
  return false;
}

static bool decompileSnapshot(__vpiHandle *handle,
                              const VPISnapshotValue &value,
                              std::string &result) {
  struct Frame {
    const VPISnapshotValue *value;
    size_t next = 0;
    bool opened = false;
  };
  std::vector<Frame> stack{{&value}};
  result.clear();
  while (!stack.empty()) {
    auto &frame = stack.back();
    const auto &node = *frame.value;
    if (!node.readable) {
      setError(handle->owner, "inactive union member has no value expression",
               vpiNotice);
      return false;
    }
    if (node.associative) {
      // A sparse value snapshot has no source spelling for the array's default
      // expression. Do not invent an assignment pattern that changes it.
      setError(handle->owner,
               "associative snapshot has no equivalent source expression",
               vpiNotice);
      return false;
    }
    if (node.exactType == vpiUnionVar) {
      if (!node.tagged || node.activeMember < 0) {
        setError(handle->owner,
                 "union value has no equivalent literal spelling", vpiNotice);
        return false;
      }
      if (frame.opened) {
        stack.pop_back();
        continue;
      }
      bool escaped = needsEscapedSpelling(node.tagName);
      result += escaped ? "tagged \\" : "tagged ";
      result += node.tagName;
      const VPISnapshotValue *active = nullptr;
      for (const auto *child : node.children)
        if (child->name == node.tagName) {
          active = child;
          break;
        }
      if (escaped || active)
        result += ' ';
      if (!active) { // A void tag contains no expression (7.3.2).
        stack.pop_back();
        continue;
      }
      frame.opened = true;
      stack.push_back({active});
      continue;
    }
    const bool pattern = node.opType == vpiAssignmentPatternOp ||
                         (node.variableView && !node.integral &&
                          (node.exactType == vpiStructVar || node.array));
    if (!pattern) {
      std::string scalar;
      if (!decompileSnapshotScalar(handle, node, scalar))
        return false;
      result += scalar;
      stack.pop_back();
      continue;
    }
    if (!frame.opened) {
      result += "'{";
      frame.opened = true;
    }
    if (frame.next == node.children.size()) {
      result += '}';
      stack.pop_back();
      continue;
    }
    if (frame.next)
      result += decompileComma;
    const auto *child = node.children[frame.next++];
    stack.push_back({child});
  }
  return true;
}

// Emit a validated source-expression tree without recursion or reevaluation.
// The original parameter default and the effective parameter value are
// separate objects; decompilation follows only the original occurrence tree.
bool decompileSourceExpression(__vpiHandle *handle, std::string &result) {
  using talos::reflection::findVPISourceOperator;
  struct Pending {
    talos_rt_design_cursor_v1 cursor{};
    uint32_t type = 0;
    uint8_t parentPrecedence = 0;
    bool parenthesizeEqual = false;
    std::string token{};
  };
  auto *context = handle->owner->context;
  auto invalid = [&] {
    setError(handle->owner, "invalid original VPI expression metadata",
             vpiInternal);
    return false;
  };
  TALOS_RT_TRY {
    std::string text;
    bool escapedIdentifier = false;
    auto append = [&](std::string_view token) {
      if (escapedIdentifier && !token.empty()) {
        if (token.front() != ' ')
          text += ' ';
        escapedIdentifier = false;
      }
      text += token;
    };
    auto token = [](std::string spelling) {
      Pending item;
      item.token = std::move(spelling);
      return item;
    };
    std::vector<Pending> pending{
        {handle->cursor, static_cast<uint32_t>(vpiTypeForHandle(handle))}};
    while (!pending.empty()) {
      Pending item = std::move(pending.back());
      pending.pop_back();
      if (!item.type) {
        append(item.token);
        continue;
      }
      if (item.type == vpiParameter) {
        VPIFixedPropertyValue nameProperty{};
        if (talos_rt_cached_vpi_fixed_property(context, item.cursor, vpiName,
                                               &nameProperty) != TALOS_RT_OK ||
            !nameProperty.stringSize || nameProperty.stringSize > SIZE_MAX)
          return invalid();
        std::string_view name(
            reinterpret_cast<const char *>(nameProperty.stringData),
            nameProperty.stringSize);
        bool escape = needsEscapedSpelling(name);
        if (escape)
          append("\\");
        append(name);
        escapedIdentifier = escape;
        continue;
      }
      if (item.type == vpiConstant) {
        VPIFixedPropertyValue classification{};
        if (talos_rt_cached_vpi_fixed_property(context, item.cursor,
                                               vpiConstType, &classification) ==
            TALOS_RT_OK) {
          if (classification.payload == vpiUnboundedConst) {
            append("$");
            continue;
          }
          if (classification.payload == vpiOneStepConst) {
            append("1step");
            continue;
          }
        }
        std::string decimal;
        if (decimalConstantSpelling(context, item.cursor, true, decimal)) {
          append(decimal);
          continue;
        }
        VPIFrozenValue value{};
        talos_rt_design_cursor_v1 semantic{};
        talos_rt_design_semantic_type_info_v1 info{};
        if (talos_rt_cached_vpi_frozen_value(context, item.cursor, &value) !=
            TALOS_RT_OK)
          return invalid();
        if (talos::reflection::isVPIFloatingLiteral(value.kindAndFlags)) {
          append(std::string_view(value.literalSpelling,
                                  value.literalSpellingSize));
          continue;
        }
        if ((value.kindAndFlags & talos::reflection::frozenValueKindMask) !=
                static_cast<uint32_t>(
                    talos::reflection::FrozenValueKind::Packed) ||
            !value.bitWidth ||
            talos_rt_cached_design_semantic_root(context, item.cursor,
                                                 &semantic) != TALOS_RT_OK ||
            talos_rt_cached_design_semantic_type_info(context, semantic,
                                                      &info) != TALOS_RT_OK)
          return invalid();
        const uint64_t bytes = (value.bitWidth - 1) / 8 + 1;
        if (bytes > UINT64_MAX / 2 || value.payloadSize != bytes * 2)
          return invalid();
        append(std::to_string(value.bitWidth));
        append((info.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) ? "'sb" : "'b");
        for (uint64_t bit = value.bitWidth; bit != 0;) {
          --bit;
          const bool v = (value.payload[bit / 8] >> (bit % 8)) & 1;
          const bool u = (value.payload[bytes + bit / 8] >> (bit % 8)) & 1;
          text += u ? (v ? 'z' : 'x') : (v ? '1' : '0');
        }
        continue;
      }
      if (item.type != vpiOperation)
        return invalid();
      VPIFixedPropertyValue property{};
      if (talos_rt_cached_vpi_fixed_property(context, item.cursor, vpiOpType,
                                             &property) != TALOS_RT_OK)
        return invalid();
      const auto *operation = findVPISourceOperator(property.payload);
      VPIRelationRange operands{};
      if (!operation ||
          talos_rt_cached_vpi_relation_range(context, item.cursor, vpiOperand,
                                             true, &operands) != TALOS_RT_OK ||
          operands.count != operation->arity)
        return invalid();
      const bool parentheses =
          operation->value == vpiMinTypMaxOp ||
          operation->precedence < item.parentPrecedence ||
          (operation->precedence == item.parentPrecedence &&
           item.parenthesizeEqual);
      if (parentheses) {
        append("(");
        pending.push_back(token(")"));
      }
      for (unsigned ordinal = operation->arity; ordinal != 0;) {
        --ordinal;
        Pending child;
        bool statement = false;
        if (talos_rt_cached_vpi_relation_target(
                context, operands.first + ordinal, &child.cursor, &child.type,
                &statement) != TALOS_RT_OK ||
            statement)
          return invalid();
        child.parentPrecedence = operation->precedence;
        child.parenthesizeEqual =
            operation->arity == 3
                ? ordinal != 2 || operation->value == vpiMinTypMaxOp
                : operation->arity == 2 &&
                      (ordinal == 0 ? operation->rightAssociative
                                    : !operation->rightAssociative);
        pending.push_back(std::move(child));
        if (ordinal != 0) {
          std::string separator =
              operation->arity == 3
                  ? std::string(1, operation->token[ordinal - 1])
                  : operation->token;
          pending.push_back(token(" " + separator + " "));
        }
      }
      if (operation->arity == 1)
        append(std::string(operation->token) + " ");
    }
    if (escapedIdentifier)
      text += ' ';
    result = std::move(text);
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not decompile original VPI expression",
             vpiSystem);
    return false;
  }
}

// Render retained syntax without evaluating live leaves or inferring a name
// from a display hierarchy. A missing exact identifier is an unavailable query.
struct TemporalSpelling {
  uint32_t code;
  const char *token;
  uint32_t precedence;
  bool rightAssociative = false;
};

// IEEE 1800-2023 Table 16-3. Value expressions use a separate precedence
// domain and always bind tighter than sequence and property operators.
const TemporalSpelling *temporalSpelling(uint32_t code) {
  static constexpr TemporalSpelling spellings[] = {
      {vpiAcceptOnOp, "accept_on", 1},
      {vpiRejectOnOp, "reject_on", 1},
      {vpiSyncAcceptOnOp, "sync_accept_on", 1},
      {vpiSyncRejectOnOp, "sync_reject_on", 1},
      {vpiAlwaysOp, "always", 1},
      {vpiEventuallyOp, "eventually", 1},
      {vpiIfOp, "if", 1},
      {vpiIfElseOp, "if", 1},
      {vpiOverlapImplyOp, "|->", 2, true},
      {vpiNonOverlapImplyOp, "|=>", 2, true},
      {vpiOverlapFollowedByOp, "#-#", 2, true},
      {vpiNonOverlapFollowedByOp, "#=#", 2, true},
      {vpiUntilOp, "until", 3, true},
      {vpiUntilWithOp, "until_with", 3, true},
      {vpiImpliesOp, "implies", 3, true},
      {vpiIffOp, "iff", 4, true},
      {vpiCompOrOp, "or", 5},
      {vpiCompAndOp, "and", 6},
      {vpiNotOp, "not", 7},
      {vpiNexttimeOp, "nexttime", 7},
      {vpiIntersectOp, "intersect", 8},
      {vpiWithinOp, "within", 9},
      {vpiThroughoutOp, "throughout", 10, true},
      {vpiUnaryCycleDelayOp, "##", 11},
      {vpiCycleDelayOp, "##", 11},
      {vpiRepeatOp, "[=", 12},
      {vpiConsecutiveRepeatOp, "[*", 12},
      {vpiGotoRepeatOp, "[->", 12},
      {vpiFirstMatchOp, "first_match", 13}};
  for (const auto &spelling : spellings)
    if (spelling.code == code)
      return &spelling;
  return nullptr;
}

// The vpiName of a design object: its design name past the last hierarchy
// or package scope separator.
static void stripHierarchicalPrefix(std::string &name) {
  size_t separator = name.rfind('.');
  size_t namespaceSeparator = name.rfind("::");
  if (namespaceSeparator != std::string::npos &&
      (separator == std::string::npos || namespaceSeparator > separator))
    name.erase(0, namespaceSeparator + 2);
  else if (separator != std::string::npos)
    name.erase(0, separator + 1);
}

static bool instantiationSpelling(__vpiHandle *declaration,
                                  std::string &spelling) {
  auto *state = declaration->owner;
  __vpiHandle scope;
  scope.owner = state;
  if (talos_rt_cached_vpi_sequence_scope(state->context, declaration->cursor,
                                         scope.cursor, scope.exactVpiType) !=
      TALOS_RT_OK) {
    setError(state, "retained sequence declaration has no exact scope",
             vpiInternal);
    return false;
  }
  std::string prefix, fullName;
  if (!nameFor(&scope, prefix) || !nameFor(declaration, fullName))
    return false;
  // A package (including a compilation unit) is serialized as its name
  // followed by "::". Other scopes use a dot in the declaration's full name.
  // Remove the exact owner's prefix to obtain the local spelling, preserving
  // every character of an escaped identifier.
  bool qualify = scope.exactVpiType == vpiPackage;
  if (!qualify)
    prefix += '.';
  if (fullName.size() <= prefix.size() ||
      fullName.compare(0, prefix.size(), prefix) != 0) {
    setError(state, "retained sequence name disagrees with its scope",
             vpiInternal);
    return false;
  }
  if (qualify)
    spelling = prefix;
  spelling.append(fullName, prefix.size(), std::string::npos);
  return true;
}

bool decompileRetainedExpression(__vpiHandle *handle, std::string &result) {
  struct Pending {
    talos_rt_design_cursor_v1 cursor{};
    uint32_t kind = 0;
    std::string_view identifier;
    std::string token;
    // A token that is a declaration's name rather than fixed syntax.
    bool nameToken = false;
    // A temporal delay, repetition or range bound.
    bool bound = false;
    uint32_t parentPrecedence = 0;
    bool parenthesizeEqual = false;
    bool temporalParent = false;
    bool clockHandoff = false;
  };
  auto *context = handle->owner->context;
  TALOS_RT_TRY {
    std::string text;
    bool escaped = false;
    auto append = [&](std::string_view value) {
      if (escaped && !value.empty()) {
        if (value.front() != ' ')
          text += ' ';
        escaped = false;
      }
      text += value;
    };
    auto appendIdentifier = [&](std::string_view identifier) {
      bool escape = needsEscapedSpelling(identifier);
      if (escape)
        append("\\");
      append(identifier);
      escaped = escape;
    };
    auto token = [](std::string value) {
      Pending item;
      item.token = std::move(value);
      return item;
    };
    std::vector<Pending> pending{{handle->matchOccurrence.offset
                                      ? handle->matchOccurrence
                                      : handle->cursor,
                                  uint32_t(vpiTypeForHandle(handle)),
                                  {},
                                  {}}};
    while (!pending.empty()) {
      Pending item = std::move(pending.back());
      pending.pop_back();
      if (!item.kind) {
        if (item.nameToken)
          appendIdentifier(item.token);
        else
          append(item.token);
        continue;
      }
      VPIExpressionInfo expression{};
      if (talos_rt_cached_vpi_expression(context, item.cursor, &expression) !=
          TALOS_RT_OK) {
        if (item.identifier.empty()) {
          setError(handle->owner,
                   "exact source reference spelling is unavailable", vpiNotice);
          return false;
        }
        appendIdentifier(item.identifier);
        continue;
      }
      bool matchProjection = expression.sourceFlags ==
                             talos::reflection::expressionMatchProjection;
      if (item.kind == vpiConstant && !matchProjection) {
        if (talos::reflection::isVPIUnbasedLiteralCode(expression.code)) {
          char spelling[] = {'\'', "01xz"[expression.code & 3]};
          append(std::string_view(spelling, sizeof(spelling)));
          continue;
        }
        std::string decimal;
        if (item.bound &&
            decimalConstantSpelling(context, item.cursor, false, decimal)) {
          append(decimal);
          continue;
        }
        __vpiHandle literal;
        literal.owner = handle->owner;
        literal.cursor = item.cursor;
        literal.exactVpiType = vpiConstant;
        std::string spelling;
        if (!decompileSourceExpression(&literal, spelling))
          return false;
        append(spelling);
        continue;
      }
      if (talos::reflection::isVPILexicalFunctionCall(item.kind)) {
        const uint8_t *spelling = nullptr;
        uint64_t size = 0;
        if (talos_rt_cached_vpi_expression_operand_identifier(
                context, item.cursor, 0, &spelling, &size) != TALOS_RT_OK)
          return false;
        append(
            std::string_view(reinterpret_cast<const char *>(spelling), size));
        continue;
      }
      std::vector<Pending> children;
      for (uint32_t index = 0; index != expression.operandCount; ++index) {
        Pending child;
        if (talos_rt_cached_vpi_expression_operand(context, item.cursor, index,
                                                   &child.cursor,
                                                   &child.kind) != TALOS_RT_OK)
          return false;
        const uint8_t *name = nullptr;
        uint64_t size = 0;
        auto status = talos_rt_cached_vpi_expression_operand_identifier(
            context, item.cursor, index, &name, &size);
        if (status == TALOS_RT_OK)
          child.identifier =
              std::string_view(reinterpret_cast<const char *>(name), size);
        else if (status != TALOS_RT_EOF)
          return false;
        children.push_back(std::move(child));
      }
      std::vector<Pending> ordered;
      bool temporal =
          expression.sourceOnly &&
          (expression.sourceFlags & talos::reflection::expressionTemporal);
      auto *syntax = temporal ? temporalSpelling(expression.code) : nullptr;
      if (temporal && !syntax)
        return false;
      const auto *operation =
          !temporal && item.kind == vpiOperation
              ? talos::reflection::findVPISourceOnlyOperator(expression.code)
              : nullptr;
      bool strong =
          expression.sourceFlags & talos::reflection::expressionStrong;
      bool sequenceStrength =
          (expression.sourceFlags &
           talos::reflection::expressionStrengthKnown) &&
          talos::reflection::vpiTemporalSequenceOperator(expression.code);
      uint32_t precedence = syntax      ? syntax->precedence
                            : operation ? operation->precedence
                                        : 0;
      bool parenthesize =
          (syntax || operation) && temporal == item.temporalParent &&
          !sequenceStrength &&
          (precedence < item.parentPrecedence ||
           (precedence == item.parentPrecedence && item.parenthesizeEqual));
      if (operation && operation->value == vpiMinTypMaxOp)
        parenthesize = true;
      if (parenthesize)
        ordered.push_back(token("("));
      if (syntax) {
        uint32_t code = expression.code;
        if (sequenceStrength)
          ordered.push_back(token(strong ? "strong(" : "weak("));
        auto child = [&](unsigned index, bool equal = false) {
          children[index].parentPrecedence = precedence;
          children[index].parenthesizeEqual = equal;
          children[index].temporalParent = true;
          ordered.push_back(std::move(children[index]));
        };
        auto range = [&](unsigned first) {
          children[first].bound = true;
          ordered.push_back(std::move(children[first]));
          if (first + 1 != children.size()) {
            ordered.push_back(token(std::string(decompileColon)));
            children[first + 1].bound = true;
            ordered.push_back(std::move(children[first + 1]));
          }
        };
        std::string keyword = syntax->token;
        if (strong && talos::reflection::vpiTemporalOperatorHasStrength(code))
          keyword = "s_" + keyword;
        switch (code) {
        case vpiAlwaysOp:
        case vpiEventuallyOp:
        case vpiNexttimeOp:
          ordered.push_back(token(std::move(keyword)));
          if (children.size() > 1) {
            ordered.push_back(token("["));
            range(1);
            ordered.push_back(token("]"));
          }
          ordered.push_back(token(" "));
          child(0);
          break;
        case vpiNotOp:
          ordered.push_back(token("not "));
          child(0);
          break;
        case vpiFirstMatchOp:
          ordered.push_back(token("first_match("));
          ordered.push_back(std::move(children[0]));
          ordered.push_back(token(")"));
          break;
        case vpiIfOp:
        case vpiIfElseOp:
        case vpiAcceptOnOp:
        case vpiRejectOnOp:
        case vpiSyncAcceptOnOp:
        case vpiSyncRejectOnOp:
          ordered.push_back(token(std::move(keyword) + " ("));
          ordered.push_back(std::move(children[0]));
          ordered.push_back(token(") "));
          child(1, code == vpiIfElseOp);
          if (code == vpiIfElseOp) {
            ordered.push_back(token(" else "));
            child(2);
          }
          break;
        case vpiCycleDelayOp:
        case vpiUnaryCycleDelayOp: {
          unsigned first = code == vpiCycleDelayOp ? 2 : 1;
          if (code == vpiCycleDelayOp) {
            child(0);
            ordered.push_back(token(" "));
          }
          bool ranged = children.size() > first + 1;
          ordered.push_back(token(ranged ? "##[" : "##"));
          range(first);
          ordered.push_back(token(ranged ? "] " : " "));
          child(first - 1, code == vpiCycleDelayOp);
          break;
        }
        case vpiRepeatOp:
        case vpiConsecutiveRepeatOp:
        case vpiGotoRepeatOp:
          child(0);
          ordered.push_back(token(std::move(keyword)));
          range(1);
          ordered.push_back(token("]"));
          break;
        default:
          child(0, syntax->rightAssociative);
          ordered.push_back(token(" " + keyword + " "));
          child(1, !syntax->rightAssociative);
          break;
        }
        if (sequenceStrength)
          ordered.push_back(token(")"));
      } else if (matchProjection) {
        ordered.push_back(token("("));
        for (size_t index = 0; index != children.size(); ++index) {
          if (index)
            ordered.push_back(token(std::string(decompileComma)));
          ordered.push_back(std::move(children[index]));
        }
        ordered.push_back(token(")"));
      } else if (talos::reflection::isVPIMatchAssignment(item.kind)) {
        if (children.size() == 1) {
          bool prefix =
              expression.code == vpiPreIncOp || expression.code == vpiPreDecOp;
          std::string spelling =
              expression.code == vpiPreIncOp || expression.code == vpiPostIncOp
                  ? "++"
                  : "--";
          if (prefix)
            ordered.push_back(token(spelling));
          ordered.push_back(std::move(children[0]));
          if (!prefix)
            ordered.push_back(token(std::move(spelling)));
        } else {
          std::string spelling = " = ";
          if (expression.code != vpiAssignmentOp) {
            const auto *op =
                talos::reflection::findVPISourceOperator(expression.code);
            if (!op)
              return false;
            spelling = std::string(" ") + op->token + "= ";
          }
          ordered.push_back(std::move(children[0]));
          ordered.push_back(token(std::move(spelling)));
          ordered.push_back(std::move(children[1]));
        }
      } else if (item.kind == vpiCaseProperty) {
        ordered.push_back(token("case ("));
        ordered.push_back(std::move(children[0]));
        ordered.push_back(token(") "));
        for (size_t index = 1; index != children.size(); ++index)
          ordered.push_back(std::move(children[index]));
        ordered.push_back(token("endcase"));
      } else if (item.kind == vpiCasePropertyItem) {
        if (children.size() == 1)
          ordered.push_back(token("default"));
        for (size_t index = 1; index != children.size(); ++index) {
          if (index != 1)
            ordered.push_back(token(std::string(decompileComma)));
          ordered.push_back(std::move(children[index]));
        }
        ordered.push_back(token(std::string(decompileColon)));
        ordered.push_back(std::move(children[0]));
        ordered.push_back(token("; "));
      } else if (item.kind == vpiMulticlockSequenceExpr) {
        bool qualified =
            expression.sourceFlags & talos::reflection::expressionStrengthKnown;
        if (qualified || item.temporalParent)
          ordered.push_back(
              token(qualified ? (strong ? "strong(" : "weak(") : "("));
        for (size_t index = 0; index != children.size(); ++index) {
          children[index].clockHandoff = index != 0;
          ordered.push_back(std::move(children[index]));
        }
        if (qualified || item.temporalParent)
          ordered.push_back(token(")"));
      } else if (item.kind == vpiClockedSeq || item.kind == vpiClockedProp) {
        if (item.clockHandoff)
          ordered.push_back(
              token(expression.sourceFlags &
                            talos::reflection::clockedSequenceStrictHandoff
                        ? " ##1 "
                        : " ##0 "));
        if (item.temporalParent)
          ordered.push_back(token("("));
        ordered.push_back(token("@("));
        ordered.push_back(std::move(children[0]));
        ordered.push_back(token(") "));
        ordered.push_back(std::move(children[1]));
        if (item.temporalParent)
          ordered.push_back(token(")"));
      } else if (operation && expression.code == vpiCastOp) {
        // A cast's Typespec is already retained by its semantic root. Render
        // a proven equivalent integral type without inventing an alias name
        // from hierarchy (6.24.1, 37.59 details 3 and 5).
        auto typeInfo = [&](talos_rt_design_cursor_v1 cursor,
                            talos_rt_design_semantic_type_info_v1 &info) {
          talos_rt_design_cursor_v1 semantic{};
          return talos_rt_cached_design_semantic_root(
                     context, cursor, &semantic) == TALOS_RT_OK &&
                 talos_rt_cached_design_semantic_type_info(
                     context, semantic, &info) == TALOS_RT_OK &&
                 talos_rt_cached_design_semantic_bit_width(
                     context, semantic, &info.bit_width) == TALOS_RT_OK;
        };
        talos_rt_design_semantic_type_info_v1 target{}, operand{};
        if (children.size() != 1 || !typeInfo(item.cursor, target) ||
            !typeInfo(children[0].cursor, operand))
          return false;
        const bool sign = target.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED;
        const bool state = target.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE;
        const char *keyword = nullptr;
        uint32_t width = 0;
        bool keywordState = false;
        switch (target.kind) {
        case TALOS_RT_DESIGN_SEMANTIC_BIT:
          keyword = "bit";
          width = 1;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
        case TALOS_RT_DESIGN_SEMANTIC_REG:
          keyword = "logic";
          width = 1;
          keywordState = true;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_BYTE:
          keyword = "byte";
          width = 8;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
          keyword = "shortint";
          width = 16;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_INT:
          keyword = "int";
          width = 32;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
          keyword = "longint";
          width = 64;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
          keyword = "integer";
          width = 32;
          keywordState = true;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_TIME:
          keyword = "time";
          width = 64;
          keywordState = true;
          break;
        }
        std::string castType;
        if (keyword && target.bit_width == width && state == keywordState)
          castType = keyword;
        else {
          // Size casts preserve the operand's state domain. Restrict this
          // normalization to plain integral vectors: nominal aggregate/enum
          // types require their exact source type spelling.
          auto scalar = target;
          talos_rt_design_cursor_v1 scalarCursor{};
          if (talos_rt_cached_design_semantic_root(
                  context, item.cursor, &scalarCursor) != TALOS_RT_OK)
            return false;
          while (scalar.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY &&
                 scalar.edge_count == 1) {
            talos_rt_design_semantic_type_edge_v1 edge{};
            if (talos_rt_cached_design_semantic_type_edge(
                    context, scalarCursor, 0, &edge) != TALOS_RT_OK ||
                edge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT ||
                talos_rt_cached_design_semantic_type_info(
                    context, edge.child, &scalar) != TALOS_RT_OK)
              return false;
            scalarCursor = edge.child;
          }
          bool integral =
              (scalar.kind >= TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL &&
               scalar.kind <= TALOS_RT_DESIGN_SEMANTIC_INTEGER) ||
              scalar.kind == TALOS_RT_DESIGN_SEMANTIC_TIME;
          if (!integral || !target.bit_width ||
              state !=
                  bool(operand.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE)) {
            setError(handle->owner, "exact cast target spelling is unavailable",
                     vpiNotice);
            return false;
          }
          castType = std::to_string(target.bit_width);
        }
        ordered.push_back(token(std::string(sign ? "signed'(" : "unsigned'(") +
                                castType + "'("));
        ordered.push_back(std::move(children[0]));
        ordered.push_back(token("))"));
      } else if (operation) {
        if (operation->arity == 1)
          ordered.push_back(token(std::string(operation->token) + " "));
        for (size_t index = 0; index != children.size(); ++index) {
          if (index) {
            std::string separator =
                operation->arity == 3
                    ? std::string(1, operation->token[index - 1])
                    : operation->token;
            ordered.push_back(token(" " + separator + " "));
          }
          children[index].parentPrecedence = operation->precedence;
          children[index].parenthesizeEqual =
              operation->arity == 3
                  ? index != 2 || operation->value == vpiMinTypMaxOp
                  : operation->arity == 2 &&
                        (index == 0 ? operation->rightAssociative
                                    : !operation->rightAssociative);
          ordered.push_back(std::move(children[index]));
        }
      } else if (item.kind == vpiOperation && expression.code == vpiListOp) {
        for (auto &child : children) {
          if (&child != children.data())
            ordered.push_back(token(std::string(decompileComma)));
          ordered.push_back(std::move(child));
        }
      } else if (item.kind == vpiOperation) {
        bool repeated = expression.code == vpiMultiConcatOp;
        ordered.push_back(token("{ "));
        if (repeated) {
          ordered.push_back(std::move(children[0]));
          ordered.push_back(token(" { "));
        }
        for (size_t index = repeated ? 1 : 0; index != children.size();
             ++index) {
          if (index != size_t(repeated))
            ordered.push_back(token(std::string(decompileComma)));
          ordered.push_back(std::move(children[index]));
        }
        ordered.push_back(token(repeated ? " } }" : " }"));
      } else if (item.kind == vpiSequenceInst) {
        // IEEE 1800-2023 37.54: an instance retains its sequence declaration
        // and then its arguments in formal order, defaults included
        // (detail 1). It is spelled as the instantiation that names them.
        if (children.empty() || children[0].kind != vpiSequenceDecl) {
          setError(handle->owner,
                   "retained sequence instance has no declaration",
                   vpiInternal);
          return false;
        }
        __vpiHandle declaration;
        declaration.owner = handle->owner;
        declaration.cursor = children[0].cursor;
        declaration.exactVpiType = vpiSequenceDecl;
        std::string spelling;
        if (!instantiationSpelling(&declaration, spelling))
          return false;
        ordered.push_back(token(std::move(spelling)));
        if (children.size() > 1) {
          ordered.push_back(token("("));
          for (size_t index = 1; index != children.size(); ++index) {
            if (index != 1)
              ordered.push_back(token(std::string(decompileComma)));
            ordered.push_back(std::move(children[index]));
          }
          ordered.push_back(token(")"));
        }
      } else if (talos::reflection::isVPIBitSelection(item.kind) ||
                 item.kind == vpiVarSelect ||
                 item.kind == vpiPartSelect ||
                 item.kind == vpiIndexedPartSelect) {
        bool singleIndex = talos::reflection::isVPIBitSelection(item.kind) ||
                           item.kind == vpiVarSelect;
        if (children.size() != (singleIndex ? 2u : 3u)) {
          setError(handle->owner, "retained selection has the wrong operands",
                   vpiInternal);
          return false;
        }
        ordered.push_back(std::move(children[0]));
        ordered.push_back(token(" [ "));
        ordered.push_back(std::move(children[1]));
        if (!singleIndex) {
          ordered.push_back(
              token(item.kind == vpiPartSelect ? std::string(decompileColon)
                    : expression.code == 1     ? " +: "
                                               : " -: "));
          ordered.push_back(std::move(children[2]));
        }
        ordered.push_back(token(" ]"));
      } else {
        setError(handle->owner, "VPI expression has no decompiled spelling",
                 vpiNotice);
        return false;
      }
      if (parenthesize)
        ordered.push_back(token(")"));
      for (auto iterator = ordered.rbegin(); iterator != ordered.rend();
           ++iterator)
        pending.push_back(std::move(*iterator));
    }
    if (escaped)
      text += ' ';
    result = std::move(text);
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not decompile retained VPI expression",
             vpiSystem);
    return false;
  }
}

extern "C" TALOS_VPI_EXPORT PLI_BYTE8 *vpi_get_str(PLI_INT32 property,
                                                   vpiHandle opaque) {
  VPICallScope vpiCallScope;
  __vpiHandle *handle = findHandle(opaque);
  if (!handle)
    return nullptr;
  std::string &scratch = handle->owner->propertyStringScratch;
  if (property == vpiType) {
    PLI_INT32 type = vpiTypeForHandle(handle);
    const auto *descriptor =
        type == vpiUndefined
            ? nullptr
            : talos::reflection::findVPIObjectKind(static_cast<uint32_t>(type));
    if (!descriptor) {
      setError(handle->owner, "VPI object type has no symbolic spelling",
               vpiNotice);
      return nullptr;
    }
    TALOS_RT_TRY {
      scratch = descriptor->apiName;
      return scratch.data();
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI type-name buffer is out of memory",
               vpiSystem);
      return nullptr;
    }
  }
  if (handle->kind != VPIHandleKind::Object) {
    setError(handle->owner, "unsupported string property for VPI handle kind",
             vpiError);
    return nullptr;
  }
  if (handle->form == VPIObjectForm::SnapshotValue) {
    if (property == vpiName && handle->snapshot->variableView) {
      if (handle->snapshot->name.empty())
        return nullptr;
      TALOS_RT_TRY {
        scratch = handle->snapshot->name;
        return scratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "could not copy snapshot member name",
                 vpiSystem);
        return nullptr;
      }
    }
    if (property != vpiDecompile) {
      setError(handle->owner, "snapshot has no source declaration string",
               vpiNotice);
      return nullptr;
    }
    TALOS_RT_TRY {
      return decompileSnapshot(handle, *handle->snapshot, scratch)
                 ? scratch.data()
                 : nullptr;
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "could not decompile VPI message value",
               vpiSystem);
      return nullptr;
    }
  }
  // Preserve the long-standing extension that gives synthetic port bits and
  // process records useful names even though those names are not properties
  // in the IEEE object diagrams.  Protected objects still reject the access.
  const bool extendedName = property == vpiName || property == vpiFullName;
  const auto *propertyDescriptor =
      extendedName ? nullptr : propertyFor(handle, property);
  if (extendedName) {
    if (handle->protectedObject) {
      setError(handle->owner,
               "property access is denied for a protected VPI object",
               vpiError);
      return nullptr;
    }
  } else if (!propertyDescriptor) {
    return nullptr;
  }
  if (propertyDescriptor &&
      propertyDescriptor->valueKind !=
          talos::reflection::VPIPropertyValueKind::String &&
      !propertyDescriptor->symbolicString) {
    setError(handle->owner, "property is not a string VPI property", vpiNotice);
    return nullptr;
  }
  if (propertyDescriptor &&
      propertyDescriptor->realization ==
          talos::reflection::VPIPropertyRealization::IndexedImage) {
    uint32_t value = 0;
    if (!indexedImagePropertyFor(handle, *propertyDescriptor, value))
      return nullptr;
    const auto *symbolic = talos::reflection::findVPIIntegerPropertyValue(
        propertyDescriptor->property, value);
    if (!symbolic || symbolic->symbolicName[0] == '\0') {
      setError(handle->owner,
               "VPI indexed integer property has no symbolic spelling",
               vpiNotice);
      return nullptr;
    }
    TALOS_RT_TRY {
      scratch = symbolic->symbolicName;
      return scratch.data();
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI symbolic-property buffer is out of memory",
               vpiSystem);
      return nullptr;
    }
  }
  // Exact optional declaration names apply to every named source kind.
  // Parameter decompilation separately uses the same declared identifier.
  const auto *imageDescriptor = propertyDescriptor;
  if (property == vpiName)
    imageDescriptor = talos::reflection::findVPIProperty(
        static_cast<uint32_t>(vpiTypeForHandle(handle)), property);
  const bool selectedName =
      property == vpiName && handle->form == VPIObjectForm::Indexed &&
      (handle->exactVpiType == vpiNetBit ||
       handle->exactVpiType == vpiRegBit) &&
      std::all_of(handle->selectionSteps.begin(), handle->selectionSteps.end(),
                  [](const VPISelectionStep &step) {
                    return !step.memberSelection && !step.associativeKey;
                  });
  __vpiHandle exactNameSource;
  if (selectedName) {
    exactNameSource.owner = handle->owner;
    exactNameSource.cursor = handle->cursor;
    exactNameSource.exactVpiType = handle->selectionRootType;
    inheritExpressionContext(exactNameSource, *handle);
  }
  VPIFixedPropertyValue optional{};
  const auto optionalStatus = optionalPropertyFor(
      selectedName ? &exactNameSource : handle, imageDescriptor, optional);
  if (optionalStatus == TALOS_RT_OK) {
    TALOS_RT_TRY {
      if (imageDescriptor->valueKind ==
          talos::reflection::VPIPropertyValueKind::String) {
        scratch.assign(reinterpret_cast<const char *>(optional.stringData),
                       static_cast<size_t>(optional.stringSize));
        if (selectedName)
          for (const auto &step : handle->selectionSteps)
            scratch += "[" + std::to_string(step.index) + "]";
        return scratch.data();
      }
      const auto *symbolic = talos::reflection::findVPIIntegerPropertyValue(
          imageDescriptor->property, static_cast<uint32_t>(optional.payload));
      if (imageDescriptor->symbolicString && symbolic &&
          symbolic->symbolicName[0]) {
        scratch = symbolic->symbolicName;
        return scratch.data();
      }
      setError(handle->owner, "VPI property has no symbolic string spelling",
               vpiNotice);
      return nullptr;
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI property string buffer is out of memory",
               vpiSystem);
      return nullptr;
    }
  }
  if (optionalStatus != TALOS_RT_EOF)
    return nullptr;
  VPIFixedPropertyValue declarationName{};
  const bool hasDeclarationName =
      property == vpiDecompile && handle->form == VPIObjectForm::Design &&
      vpiTypeForHandle(handle) == vpiParameter &&
      talos_rt_cached_vpi_fixed_property(handle->owner->context, handle->cursor,
                                         vpiName,
                                         &declarationName) == TALOS_RT_OK;
  if (propertyDescriptor &&
      (propertyDescriptor->realization ==
           talos::reflection::VPIPropertyRealization::FixedImage ||
       propertyDescriptor->realization ==
           talos::reflection::VPIPropertyRealization::DefinitionImage)) {
    if (propertyDescriptor->symbolicString &&
        propertyDescriptor->valueKind ==
            talos::reflection::VPIPropertyValueKind::Integer) {
      VPIFixedPropertyValue value{};
      if (!fixedPropertyFor(handle, *propertyDescriptor, value) ||
          value.kind != static_cast<uint8_t>(propertyDescriptor->valueKind))
        return nullptr;
      const auto *symbolic = talos::reflection::findVPIIntegerPropertyValue(
          propertyDescriptor->property, static_cast<uint32_t>(value.payload));
      if (!symbolic || symbolic->symbolicName[0] == '\0') {
        setError(handle->owner,
                 "VPI integer property value has no symbolic spelling",
                 vpiNotice);
        return nullptr;
      }
      TALOS_RT_TRY {
        scratch = symbolic->symbolicName;
        return scratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "VPI symbolic-property buffer is out of memory",
                 vpiSystem);
        return nullptr;
      }
    }
    if (propertyDescriptor->valueKind !=
        talos::reflection::VPIPropertyValueKind::String) {
      setError(handle->owner, "property is not a string VPI property",
               vpiNotice);
      return nullptr;
    }
    VPIFixedPropertyValue value{};
    if (!fixedPropertyFor(handle, *propertyDescriptor, value) ||
        value.kind != static_cast<uint8_t>(propertyDescriptor->valueKind))
      return nullptr;
    if (property == vpiDefFile && value.stringSize == 0)
      return nullptr;
    TALOS_RT_TRY {
      scratch.assign(reinterpret_cast<const char *>(value.stringData),
                     static_cast<size_t>(value.stringSize));
      return scratch.data();
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI property string buffer is out of memory",
               vpiSystem);
      return nullptr;
    }
  }
  if (property == vpiDecompile) {
    if (handle->matchOccurrence.offset)
      return decompileRetainedExpression(handle, scratch) ? scratch.data()
                                                          : nullptr;
    VPIExpressionInfo expression{};
    if (handle->form == VPIObjectForm::Design && !handle->statement &&
        talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                       &expression) == TALOS_RT_OK)
      return decompileRetainedExpression(handle, scratch) ? scratch.data()
                                                          : nullptr;
    if (hasDeclarationName)
      return decompileSourceExpression(handle, scratch) ? scratch.data()
                                                        : nullptr;
    const auto type = vpiTypeForHandle(handle);
    if (handle->form == VPIObjectForm::Design &&
        (type == vpiConstant || type == vpiOperation)) {
      talos_rt_design_info_v1 info{};
      if (!infoFor(handle, info))
        return nullptr;
      if (info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT)
        return decompileSourceExpression(handle, scratch) ? scratch.data()
                                                          : nullptr;
    }
    if (!nameFor(handle, scratch) || scratch.empty())
      return nullptr;
    talos_rt_design_cursor_v1 parent{};
    const uint8_t *parentName = nullptr;
    uint64_t parentNameSize = 0;
    if (talos_rt_cached_design_parent(handle->owner->context, handle->cursor,
                                      &parent) == TALOS_RT_OK &&
        talos_rt_cached_design_name(handle->owner->context, parent, &parentName,
                                    &parentNameSize) == TALOS_RT_OK &&
        parentNameSize != 0 && scratch.size() > parentNameSize &&
        std::memcmp(scratch.data(), parentName,
                    static_cast<size_t>(parentNameSize)) == 0) {
      size_t separator = static_cast<size_t>(parentNameSize);
      if (scratch[separator] == '.')
        scratch.erase(0, separator + 1);
      else if (scratch.size() > separator + 1 && scratch[separator] == ':' &&
               scratch[separator + 1] == ':')
        scratch.erase(0, separator + 2);
    }
    return scratch.data();
  }
  uint32_t objectType = static_cast<uint32_t>(vpiTypeForHandle(handle));
  const bool concreteTypespec = talos::reflection::vpiObjectSetContains(
      talos::reflection::VPIObjectSetID::ConcreteTypespecObjects, objectType);
  if (handle->form == VPIObjectForm::Indexed && objectType == vpiPortBit &&
      property == vpiName)
    return nullptr;
  if (property == vpiFullName &&
      (objectType == vpiIODecl || isSemanticObjectForm(handle->form) ||
       concreteTypespec)) {
    propertyFor(handle, property);
    return nullptr;
  }
  if (property == vpiFullName && handle->form == VPIObjectForm::Design &&
      (objectType == vpiParameter || objectType == vpiTypeParameter)) {
    talos_rt_design_cursor_v1 scope{};
    if (talos_rt_cached_vpi_definition_member_scope(
            handle->owner->context, handle->cursor, &scope) == TALOS_RT_OK) {
      const uint8_t *local = nullptr, *parent = nullptr;
      uint64_t localSize = 0, parentSize = 0;
      if (talos_rt_cached_design_name(handle->owner->context, handle->cursor,
                                      &local, &localSize) != TALOS_RT_OK ||
          talos_rt_cached_design_name(handle->owner->context, scope, &parent,
                                      &parentSize) != TALOS_RT_OK)
        return nullptr;
      TALOS_RT_TRY {
        scratch.assign(reinterpret_cast<const char *>(parent), parentSize);
        scratch.push_back('.');
        scratch.append(reinterpret_cast<const char *>(local), localSize);
        return scratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "could not materialize parameter full name",
                 vpiSystem);
        return nullptr;
      }
    }
  }
  if (property == vpiFullName && objectType == vpiRefObj &&
      handle->form == VPIObjectForm::Design) {
    const uint8_t *memberName = nullptr;
    uint64_t memberNameSize = 0;
    VPIRelationRange range{};
    talos_rt_design_cursor_v1 instance{};
    uint32_t instanceType = 0;
    bool statement = false;
    if (talos_rt_cached_design_name(handle->owner->context, handle->cursor,
                                    &memberName,
                                    &memberNameSize) != TALOS_RT_OK ||
        memberNameSize == 0 ||
        talos_rt_cached_vpi_relation_range(handle->owner->context,
                                           handle->cursor, vpiInstance, false,
                                           &range) != TALOS_RT_OK ||
        talos_rt_cached_vpi_relation_target(handle->owner->context, range.first,
                                            &instance, &instanceType,
                                            &statement) != TALOS_RT_OK ||
        statement)
      return nullptr;
    const uint8_t *instanceName = nullptr;
    uint64_t instanceNameSize = 0;
    if (talos_rt_cached_design_name(handle->owner->context, instance,
                                    &instanceName,
                                    &instanceNameSize) != TALOS_RT_OK ||
        instanceNameSize == 0)
      return nullptr;
    TALOS_RT_TRY {
      scratch.assign(reinterpret_cast<const char *>(instanceName),
                     static_cast<size_t>(instanceNameSize));
      scratch.push_back('.');
      scratch.append(reinterpret_cast<const char *>(memberName),
                     static_cast<size_t>(memberNameSize));
      return scratch.data();
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "could not materialize RefObj full name",
               vpiSystem);
      return nullptr;
    }
  }
  if (isSemanticObjectForm(handle->form) && property == vpiName) {
    if (handle->form == VPIObjectForm::TypespecMember) {
      talos_rt_design_semantic_type_edge_v1 edge{};
      if (!semanticEdge(handle, handle->semanticCursor, handle->semanticEdge,
                        edge) ||
          edge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER ||
          edge.name_size == 0)
        return nullptr;
      TALOS_RT_TRY {
        scratch.assign(reinterpret_cast<const char *>(edge.name),
                       static_cast<size_t>(edge.name_size));
        return scratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "could not materialize member name", vpiSystem);
        return nullptr;
      }
    }
    if (handle->form != VPIObjectForm::Typespec)
      return nullptr;
    talos_rt_design_semantic_type_info_v1 info{};
    if (!semanticTypeInfo(handle, handle->semanticCursor, info) ||
        (info.kind != TALOS_RT_DESIGN_SEMANTIC_CLASS &&
         info.kind != TALOS_RT_DESIGN_SEMANTIC_PROCESS &&
         info.kind != TALOS_RT_DESIGN_SEMANTIC_MAILBOX &&
         info.kind != TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE &&
         info.kind != TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE))
      return nullptr;
    TALOS_RT_TRY {
      if (info.name_size != 0) {
        scratch.assign(reinterpret_cast<const char *>(info.name),
                       static_cast<size_t>(info.name_size));
      } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS) {
        scratch = "process";
      } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE) {
        scratch = "semaphore";
      } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX) {
        scratch = "mailbox$" + std::to_string(handle->semanticCursor.offset);
      } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS &&
                 info.identity_target.offset != 0) {
        const uint8_t *name = nullptr;
        uint64_t size = 0;
        if (talos_rt_cached_design_name(handle->owner->context,
                                        info.identity_target, &name,
                                        &size) != TALOS_RT_OK ||
            size == 0)
          return nullptr;
        scratch.assign(reinterpret_cast<const char *>(name),
                       static_cast<size_t>(size));
        size_t dot = scratch.rfind('.');
        size_t colon = scratch.rfind("::");
        if (colon != std::string::npos &&
            (dot == std::string::npos || colon > dot))
          scratch.erase(0, colon + 2);
        else if (dot != std::string::npos)
          scratch.erase(0, dot + 1);
      } else {
        return nullptr;
      }
      return scratch.data();
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "could not materialize typespec name", vpiSystem);
      return nullptr;
    }
  }
  if (property == vpiName || property == vpiFullName) {
    if (handle->form == VPIObjectForm::Design &&
        (objectType == vpiBitSelect || objectType == vpiVarSelect)) {
      vpiHandle indexHandle = vpi_handle(vpiIndex, opaque);
      if (!indexHandle)
        return nullptr;
      int64_t index = 0;
      bool known = readKnownExpressionInteger(findHandle(indexHandle), index);
      vpi_release_handle(indexHandle);
      if (!known) {
        setError(handle->owner, "selected object has no known index",
                 vpiNotice);
        return nullptr;
      }
      vpiHandle parent = vpi_handle(vpiParent, opaque);
      if (!parent)
        return nullptr;
      // Build the name in its own string: the parent's name may live in this
      // context's string buffer, which the result then replaces.
      const char *base = vpi_get_str(property, parent);
      std::string name;
      bool built = false;
      TALOS_RT_TRY {
        if (base) {
          name = base;
          name += "[" + std::to_string(index) + "]";
          built = true;
        }
      }
      TALOS_RT_CATCH_ALL {}
      vpi_release_handle(parent);
      if (!base)
        return nullptr;
      if (!built) {
        setError(handle->owner, "could not materialize selection name",
                 vpiSystem);
        return nullptr;
      }
      scratch = std::move(name);
      return scratch.data();
    }
    if ((objectType == vpiNetBit || objectType == vpiRegBit) &&
        isSourceSelection(handle)) {
      const auto *policy = valuePolicyFor(handle);
      VPIValueSource source{};
      VPISelectedSpan span{};
      if (!policy || !valueSourceFor(handle, *policy, source) ||
          selectedObjectSpan(handle, source, 1, false, span) != TALOS_RT_OK) {
        setError(handle->owner, "selected bit has no current existing name",
                 vpiNotice);
        return nullptr;
      }
      __vpiHandle parent;
      parent.owner = handle->owner;
      parent.cursor = span.cursor;
      parent.exactVpiType = span.exactType;
      inheritExpressionContext(parent, *handle);
      talos_rt_design_cursor_v1 semanticCursor{};
      talos_rt_design_semantic_type_info_v1 semantic{};
      if (!semanticCursorFor(&parent, semanticCursor) ||
          talos_rt_cached_design_semantic_type_info(handle->owner->context,
                                                    semanticCursor,
                                                    &semantic) != TALOS_RT_OK ||
          !nameFor(&parent, scratch))
        return nullptr;
      bool hasRange =
          (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0;
      bool ascending = hasRange && semantic.range_left < semantic.range_right;
      __int128 index = hasRange ? semantic.range_right : 0;
      index += ascending ? -static_cast<__int128>(span.offset) : span.offset;
      if (index < INT64_MIN || index > INT64_MAX)
        return nullptr;
      if (property == vpiName) {
        VPIFixedPropertyValue exact{};
        auto nameStatus = talos_rt_cached_vpi_fixed_property(
            handle->owner->context, parent.cursor, vpiName, &exact);
        if (nameStatus == TALOS_RT_OK) {
          scratch.assign(reinterpret_cast<const char *>(exact.stringData),
                         static_cast<size_t>(exact.stringSize));
        } else if (nameStatus == TALOS_RT_EOF) {
          size_t dot = scratch.rfind('.'), colon = scratch.rfind("::");
          if (colon != std::string::npos &&
              (dot == std::string::npos || colon > dot))
            scratch.erase(0, colon + 2);
          else if (dot != std::string::npos)
            scratch.erase(0, dot + 1);
        } else
          return nullptr;
      }
      scratch += "[" + std::to_string(static_cast<int64_t>(index)) + "]";
      return scratch.data();
    }
    if (property == vpiName && objectType == vpiModport) {
      VPIModportBinding binding{};
      if (talos_rt_cached_vpi_modport_binding(
              handle->owner->context, handle->cursor, &binding) != TALOS_RT_OK)
        return nullptr;
      TALOS_RT_TRY {
        scratch.assign(reinterpret_cast<const char *>(binding.name),
                       static_cast<size_t>(binding.nameSize));
        return scratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "could not materialize modport name",
                 vpiSystem);
        return nullptr;
      }
    }
    if (property == vpiName) {
      VPIClassMemberBinding member{};
      if (talos_rt_cached_vpi_class_member(
              handle->owner->context, handle->cursor, &member) == TALOS_RT_OK) {
        return nameFor(handle, scratch, true) ? scratch.data() : nullptr;
      }
    }
    if (property == vpiFullName && handle->dynamicObject) {
      VPIClassMemberBinding member{};
      if (talos_rt_cached_vpi_class_member(
              handle->owner->context, handle->cursor, &member) == TALOS_RT_OK &&
          !member.isStatic && !member.isMethod)
        return nullptr;
    }
    bool localName =
        talos::reflection::hasVPILocalDeclarationDirection(objectType);
    if (!handle->statement &&
        (property == vpiName || isVariableVPIKind(objectType))) {
      talos_rt_design_info_v1 info{};
      if (!infoFor(handle, info))
        return nullptr;
      if (isAssertionLocal(info)) {
        if (property == vpiFullName)
          return nullptr;
        localName = true;
      }
      if (property == vpiName &&
          info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
          concreteTypespec && handle->exactVpiType != vpiClassTypespec &&
          (info.capabilities & TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC) == 0)
        return nullptr;
    }
    if (property == vpiName && objectType == vpiSysFuncCall &&
        handle->form == VPIObjectForm::Design && !handle->statement) {
      const uint8_t *spelling = nullptr;
      uint64_t size = 0;
      if (talos_rt_cached_vpi_expression_operand_identifier(
              handle->owner->context, handle->cursor, 0, &spelling, &size) ==
          TALOS_RT_OK) {
        auto name = talos::reflection::lexicalSystemFunction(
            std::string_view(reinterpret_cast<const char *>(spelling), size));
        TALOS_RT_TRY {
          scratch = name;
          return scratch.data();
        }
        TALOS_RT_CATCH_ALL {
          setError(handle->owner, "VPI name buffer is out of memory",
                   vpiSystem);
          return nullptr;
        }
      }
    }
    __vpiHandle callee;
    __vpiHandle *nameSource = handle;
    if (property == vpiName && objectType == vpiFuncCall &&
        handle->form == VPIObjectForm::Design &&
        talos_rt_cached_vpi_expression_operand(
            handle->owner->context, handle->cursor, 0, &callee.cursor,
            &callee.exactVpiType) == TALOS_RT_OK &&
        callee.exactVpiType == vpiFunction) {
      callee.owner = handle->owner;
      nameSource = &callee;
    }
    if (!nameFor(nameSource, scratch))
      return nullptr;
    if (scratch.empty())
      return nullptr;
    if (property == vpiFullName && handle->statement) {
      if (!fullNameForStatement(handle, scratch))
        return nullptr;
      return scratch.data();
    }
    if (property == vpiName && handle->statement) {
      if (scratch.size() > 2 && scratch.front() == '\\' &&
          scratch.back() == ' ') {
        scratch.pop_back();
        scratch.erase(0, 1);
      }
      return scratch.data();
    }
    if (property == vpiName && !localName) {
      if (handle->exactVpiType == vpiPackage && scratch.size() >= 2 &&
          scratch.compare(scratch.size() - 2, 2, "::") == 0)
        scratch.resize(scratch.size() - 2);
      stripHierarchicalPrefix(scratch);
    }
    return scratch.data();
  }
  if (property == vpiFile) {
    if (handle->originalTypeDefault) {
      VPITypeDefaultInfo original{};
      if (talos_rt_cached_vpi_type_default(handle->owner->context,
                                           handle->cursor,
                                           &original) != TALOS_RT_OK ||
          !original.fileSize)
        return nullptr;
      scratch.assign(reinterpret_cast<const char *>(original.file),
                     original.fileSize);
      return scratch.data();
    }
    const uint8_t *file = nullptr;
    uint64_t size = 0;
    uint32_t line = 0, column = 0;
    if (talos_rt_cached_design_source(handle->owner->context, handle->cursor,
                                      &file, &size, &line,
                                      &column) != TALOS_RT_OK)
      return nullptr;
    if (size == 0) {
      scratch.clear();
      return nullptr;
    }
    scratch.assign(reinterpret_cast<const char *>(file),
                   static_cast<size_t>(size));
    return scratch.data();
  }
  setError(handle->owner, "unsupported string VPI property", vpiNotice);
  return nullptr;
}

// Remember a successful general read of a fixed integral design object so the
// next vpi_get_value of this handle loads its bits directly. Everything the
// general path resolved for it is static: the object, its policy and type,
// and its state range (IEEE 1800-2023 38.15). Anything that is not (automatic
// frames, class objects, selections, expressions, frozen or managed values)
// keeps the general path.
void cacheValueRead(__vpiHandle *handle,
                    const talos::reflection::VPIValuePolicyDescriptor &policy,
                    const VPIValueSource &source, uint32_t semanticKind,
                    bool isSigned) {
  if (handle->kind != VPIHandleKind::Object ||
      handle->form != VPIObjectForm::Design || handle->dynamicObject ||
      handle->logicalProcess || handle->frameActivation ||
      handle->localDeclarationID || handle->expressionFrameActivation ||
      !handle->selectionSteps.empty() || source.form != VPIObjectForm::Design ||
      source.cursor.offset != handle->cursor.offset ||
      source.selectionBitOffset != 0 || source.primitiveValue ||
      source.policy != &policy || source.exactType == vpiStringVar) {
    handle->valueRead.uncacheable = true;
    return;
  }
  talos_rt_context *context = handle->owner->context;
  VPIExpressionInfo expression{};
  VPIFrozenValue frozen{};
  VPIClassMemberBinding member{};
  if (talos_rt_cached_vpi_expression(context, source.cursor, &expression) ==
          TALOS_RT_OK ||
      talos_rt_cached_vpi_frozen_value(context, source.cursor, &frozen) ==
          TALOS_RT_OK ||
      talos_rt_cached_vpi_class_member(context, source.cursor, &member) ==
          TALOS_RT_OK) {
    handle->valueRead.uncacheable = true;
    return;
  }
  uint64_t stateOffset = 0, stateWidth = 0;
  bool fourState = false;
  if (talos_rt_design_state_location(context, source.cursor, &stateOffset,
                                     &stateWidth, &fourState) != TALOS_RT_OK ||
      stateWidth > 64 || stateWidth != source.info.bit_width) {
    handle->valueRead.uncacheable = true;
    return;
  }
  auto &read = handle->valueRead;
  read.policy = &policy;
  read.semanticCursor = source.semanticCursor;
  read.hasSemanticCursor = source.hasSemanticCursor;
  read.info = source.info;
  read.exactType = source.exactType;
  read.semanticKind = semanticKind;
  read.isSigned = isSigned;
  read.stateOffset = stateOffset;
  read.stateWidth = stateWidth;
  read.fourState = fourState;
  read.ready = true;
}

static void readUdpTableEntry(__vpiHandle *handle, p_vpi_value destination) {
  using namespace talos::reflection;
  VPIFrozenValue row{};
  if (talos_rt_cached_vpi_frozen_value(handle->owner->context, handle->cursor,
                                       &row) != TALOS_RT_OK ||
      !isVPIUdpTableEntry(row.kindAndFlags)) {
    setError(handle->owner, "UDP table entry has no authored row", vpiInternal);
    return;
  }
  size_t symbols = row.payloadSize / 2;
  TALOS_RT_TRY {
    if (destination->format == vpiStringVal) {
      auto &text = handle->owner->valueStringScratch;
      text.clear();
      // LRM 56916–56922 and 72223–72237 describe the fields and show
      // decompiled rows without whitespace or a terminating semicolon.
      bool sequential = row.kindAndFlags & udpTableSequential;
      size_t inputs = symbols - (sequential ? 2 : 1);
      for (size_t index = 0; index < symbols; ++index) {
        if (index >= inputs)
          text.push_back(':');
        char first = row.payload[index * 2];
        char second = row.payload[index * 2 + 1];
        if (second)
          text.push_back('(');
        text.push_back(first);
        if (second) {
          text.push_back(second);
          text.push_back(')');
        }
      }
      destination->value.str = text.data();
    } else {
      // LRM 72081–72087 and 72232–72237. Four two-byte symbols fit
      // in each vector word pair, most-significant pair first.
      constexpr size_t symbolsPerVector = 4;
      auto &vector = handle->owner->vectorScratch;
      vector.assign((symbols - 1) / symbolsPerVector + 1, {});
      for (size_t index = 0; index < symbols; ++index) {
        size_t slot = index % symbolsPerVector;
        auto &word = vector[index / symbolsPerVector];
        auto &plane = slot < 2 ? word.aval : word.bval;
        uint32_t symbol =
            udpTableSymbol(row.payload[index * 2], row.payload[index * 2 + 1]);
        plane |= symbol << (slot % 2 == 0 ? 16 : 0);
      }
      destination->value.vector = vector.data();
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not format UDP table entry", vpiSystem);
  }
}

extern "C" TALOS_VPI_EXPORT void vpi_get_value(vpiHandle opaque,
                                               p_vpi_value destination) {
  VPICallScope vpiCallScope;
  __vpiHandle *handle = validate(opaque);
  if (!handle)
    return;
  if (!destination) {
    setError(handle->owner, "VPI value destination is null");
    return;
  }
  // A handle whose source was resolved once skips straight to its bits.
  const bool cached = handle->valueRead.ready;
  const talos::reflection::VPIValuePolicyDescriptor *policy = nullptr;
  VPIValueSource source{};
  if (cached) {
    const auto &read = handle->valueRead;
    policy = read.policy;
    source.form = VPIObjectForm::Design;
    source.cursor = handle->cursor;
    source.semanticCursor = read.semanticCursor;
    source.info = read.info;
    source.exactType = read.exactType;
    source.hasSemanticCursor = read.hasSemanticCursor;
    source.policy = policy;
  } else {
    if (!allowProtectedSource(handle, "vpi_get_value"))
      return;
    if (unretainedCallValue(handle))
      return;
    if (handle->form == VPIObjectForm::SnapshotValue &&
        (!handle->snapshot->readable ||
         (handle->snapshot->variableView && !handle->snapshot->integral &&
          (handle->snapshot->exactType == vpiUnionVar ||
           handle->snapshot->exactType == vpiStructVar ||
           handle->snapshot->array)))) {
      setError(handle->owner, "snapshot member has no whole readable value",
               vpiNotice);
      return;
    }
    if (handle->form == VPIObjectForm::SnapshotValue &&
        handle->snapshot->opType) {
      setError(handle->owner,
               "aggregate snapshot values are available through operands",
               vpiNotice);
      return;
    }
    policy = valuePolicyFor(handle);
    if (!policy)
      return;
    if (!valueSourceFor(handle, *policy, source))
      return;
    if (source.exactType == vpiConstant && !source.hasSemanticCursor &&
        source.form == VPIObjectForm::Design) {
      VPIFixedPropertyValue classification{};
      if (talos_rt_cached_vpi_fixed_property(handle->owner->context,
                                             source.cursor, vpiConstType,
                                             &classification) == TALOS_RT_OK &&
          classification.payload == vpiOneStepConst) {
        // IEEE 1800-2023 3.14.3. A step is exactly one global precision tick.
        if (destination->format == vpiObjTypeVal)
          destination->format = vpiTimeVal;
        if (destination->format == vpiTimeVal) {
          handle->owner->timeScratch = {vpiSimTime, 0, 1, 0.0};
          destination->value.time = &handle->owner->timeScratch;
        } else if (destination->format == vpiIntVal) {
          destination->value.integer = 1;
        } else {
          setError(handle->owner,
                   "value format is unavailable for a one-step constant",
                   vpiNotice);
        }
        return;
      }
    }
  }
  if (destination->format == vpiObjTypeVal &&
      handle->form == VPIObjectForm::IntegralConstant)
    destination->format = vpiIntVal;
  else if (destination->format == vpiObjTypeVal)
    if (!resolveObjectTypeValueFormat(handle, source, destination->format))
      return;
  if (!talos::reflection::acceptsVPIValueFormat(
          *source.policy, static_cast<uint32_t>(destination->format))) {
    setError(handle->owner, "value format is not valid for this VPI object",
             vpiNotice);
    return;
  }
  if (handle->form == VPIObjectForm::SnapshotValue &&
      handle->snapshot->isString && destination->format != vpiStringVal &&
      destination->format != vpiVectorVal) {
    setError(handle->owner,
             "a string constant requires vpiStringVal or vpiVectorVal",
             vpiNotice);
    return;
  }
  if (!cached &&
      (!valueRequirementsSatisfied(handle, source, *policy) ||
       (source.policy != policy &&
        !valueRequirementsSatisfied(handle, source, *source.policy))))
    return;
  const PLI_INT32 exactType = static_cast<PLI_INT32>(source.exactType);
  if (exactType == vpiTableEntry) {
    readUdpTableEntry(handle, destination);
    return;
  }
  VPIFrozenValue immutableValue{};
  bool immutableString =
      (exactType == vpiAttribute || exactType == vpiSpecParam) &&
      talos_rt_cached_vpi_frozen_value(handle->owner->context, source.cursor,
                                       &immutableValue) == TALOS_RT_OK &&
      immutableValue.kindAndFlags ==
          uint32_t(talos::reflection::FrozenValueKind::String);
  const bool managedStringSource =
      exactType == vpiStringVar && source.form != VPIObjectForm::SnapshotValue;
  std::optional<ContextTransaction> stringTransaction;
  std::optional<ManagedExecutionScope> stringManaged;
  if (managedStringSource) {
    stringTransaction.emplace(handle->owner->context);
    stringManaged.emplace(handle->owner->context);
    if (stringManaged->getStatus() != TALOS_RT_OK ||
        !stringManaged->getLane()) {
      setError(handle->owner, "managed string VPI query cannot enter GC scope",
               vpiInternal);
      return;
    }
  }
  std::vector<uint64_t> &value = handle->owner->readValueScratch;
  std::vector<uint64_t> &unknown = handle->owner->readUnknownScratch;
  talos_rt_managed_word_v1 rootedString = 0;
  std::optional<ScopedManagedWordRoot> stringRoot;
  if (managedStringSource) {
    if (!readManagedStateWord(handle, source, rootedString))
      return;
    if (talos_rt_v1_gc_candidate_root(handle->owner->context, rootedString,
                                      TALOS_RT_MANAGED_ROOT_KIND_STRING) !=
        rootedString) {
      setError(handle->owner, "invalid managed string in VPI design state",
               vpiInternal);
      return;
    }
    stringRoot.emplace(stringManaged->getLane(), &rootedString);
    if (stringRoot->getStatus() != TALOS_RT_OK ||
        talos_rt_validate_string(handle->owner->context, rootedString) !=
            TALOS_RT_OK) {
      setError(handle->owner, "invalid managed string in VPI design state",
               vpiInternal);
      return;
    }
  } else if (cached) {
    const auto &read = handle->valueRead;
    TALOS_RT_TRY {
      value.resize(1);
      unknown.resize(1);
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI value buffer is out of memory", vpiSystem);
      return;
    }
    if (talos_rt_read_state_word(handle->owner->context, read.stateOffset,
                                 read.stateWidth, read.fourState, value.data(),
                                 unknown.data()) != TALOS_RT_OK) {
      setError(handle->owner, "VPI design read failed");
      return;
    }
  } else if (!immutableString && !readValue(handle, source, value, unknown)) {
    return;
  }
  uint64_t width = source.info.bit_width;
  uint32_t semanticKind = TALOS_RT_DESIGN_SEMANTIC_UNKNOWN;
  if (cached) {
    semanticKind = handle->valueRead.semanticKind;
  } else if (source.hasSemanticCursor) {
    talos_rt_design_semantic_type_info_v1 semantic{};
    if (talos_rt_cached_design_semantic_type_info(handle->owner->context,
                                                  source.semanticCursor,
                                                  &semantic) == TALOS_RT_OK)
      semanticKind = semantic.kind;
  }
  const bool realSource = semanticKind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL ||
                          semanticKind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
                          semanticKind == TALOS_RT_DESIGN_SEMANTIC_REALTIME ||
                          exactType == vpiShortRealVar ||
                          exactType == vpiShortRealNet ||
                          exactType == vpiRealVar || exactType == vpiRealNet;
  const bool stringSource = immutableString ||
                            semanticKind == TALOS_RT_DESIGN_SEMANTIC_STRING ||
                            exactType == vpiStringVar;
  double sourceReal = 0;
  if (realSource) {
    if (!decodeRealBits(handle, exactType, width, value[0], sourceReal))
      return;
    if (destination->format == vpiRealVal) {
      destination->value.real = sourceReal;
      return;
    }
    if (destination->format == vpiStringVal) {
      char rendered[32]{};
      const int length =
          std::snprintf(rendered, sizeof(rendered), "%.16g", sourceReal);
      if (length < 0) {
        setError(handle->owner, "could not format real VPI value", vpiSystem);
        return;
      }
      TALOS_RT_TRY {
        handle->owner->valueStringScratch.assign(rendered,
                                                 static_cast<size_t>(length));
        destination->value.str = handle->owner->valueStringScratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "could not format real VPI value", vpiSystem);
      }
      return;
    }
    const long double rounded =
        std::round(static_cast<long double>(sourceReal));
    if (!std::isfinite(sourceReal) ||
        rounded <
            static_cast<long double>(std::numeric_limits<int64_t>::min()) ||
        rounded >
            static_cast<long double>(std::numeric_limits<int64_t>::max())) {
      setError(handle->owner, "real VPI value cannot be converted to integer",
               vpiNotice);
      return;
    }
    TALOS_RT_TRY {
      value.assign(1, static_cast<uint64_t>(static_cast<int64_t>(rounded)));
      unknown.assign(1, 0);
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "could not convert real VPI value", vpiSystem);
      return;
    }
    width = 64;
  } else if (stringSource) {
    char scratch[8]{};
    const char *bytes = nullptr;
    uint64_t size = 0;
    if (immutableString) {
      bytes = reinterpret_cast<const char *>(immutableValue.payload);
      size = immutableValue.payloadSize;
    } else if (handle->form == VPIObjectForm::SnapshotValue &&
               handle->snapshot->isString) {
      bytes = handle->snapshot->string.data();
      size = handle->snapshot->string.size();
    } else {
      talos_rt_string_v1 string =
          managedStringSource ? rootedString
                              : static_cast<talos_rt_string_v1>(value[0]);
      if (talos_rt_v1_string_view(string, scratch, &bytes, &size) !=
          TALOS_RT_OK) {
        setError(handle->owner, "could not read SystemVerilog string value",
                 vpiInternal);
        return;
      }
    }
    if (destination->format == vpiStringVal) {
      if (size > std::numeric_limits<size_t>::max()) {
        setError(handle->owner,
                 "SystemVerilog string exceeds VPI host capacity", vpiSystem);
        return;
      }
      TALOS_RT_TRY {
        handle->owner->valueStringScratch.assign(bytes ? bytes : "",
                                                 static_cast<size_t>(size));
        destination->value.str = handle->owner->valueStringScratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "could not materialize VPI string value",
                 vpiSystem);
      }
      return;
    }
    TALOS_RT_TRY {
      if (size > std::numeric_limits<size_t>::max() ||
          !packStringValue(
              std::string_view(bytes ? bytes : "", static_cast<size_t>(size)),
              value, unknown, width)) {
        setError(handle->owner,
                 "SystemVerilog string exceeds VPI host capacity", vpiSystem);
        return;
      }
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "could not convert VPI string value", vpiSystem);
      return;
    }
  }
  const bool isSigned = cached ? handle->valueRead.isSigned
                               : valueSigned(handle, source) || realSource;
  if (!cached && !handle->valueRead.uncacheable && !realSource && !stringSource)
    cacheValueRead(handle, *policy, source, semanticKind, isSigned);
  TALOS_RT_TRY {
    switch (destination->format) {
    case vpiVectorVal: {
      size_t words = 0;
      if (width != 0 && !checkedWordCount(width, 32, words)) {
        setError(handle->owner, "VPI vector result exceeds host capacity",
                 vpiSystem);
        return;
      }
      handle->owner->vectorScratch.resize(words);
      destination->value.vector = handle->owner->vectorScratch.data();
      for (size_t word = 0; word != words; ++word) {
        uint32_t a = 0, b = 0;
        for (unsigned bit = 0; bit != 32; ++bit) {
          size_t absolute = word * 32 + bit;
          if (absolute >= width)
            break;
          bool v = logicBit(value, absolute);
          bool u = logicBit(unknown, absolute);
          a |= static_cast<uint32_t>(v != u) << bit;
          b |= static_cast<uint32_t>(u) << bit;
        }
        destination->value.vector[word] = {a, b};
      }
      break;
    }
    case vpiIntVal: {
      uint32_t low = width == 0 ? 0 : value[0] & ~unknown[0];
      if (isSigned && width != 0 && width < 32 &&
          (low & (uint32_t{1} << (width - 1))))
        low |= ~uint32_t{0} << width;
      destination->value.integer = static_cast<PLI_INT32>(low);
      break;
    }
    case vpiScalarVal: {
      bool v = width != 0 && logicBit(value, 0);
      bool u = width != 0 && logicBit(unknown, 0);
      destination->value.scalar = !u ? (v ? vpi1 : vpi0) : (v ? vpiZ : vpiX);
      if (width != 0 &&
          (source.info.kind == TALOS_RT_DESIGN_RECORD_NET ||
           source.primitiveValue) &&
          u && !v) {
        const uint64_t offset = source.form == VPIObjectForm::Indexed
                                    ? source.selectionBitOffset
                                    : 0;
        uint16_t range = source.primitiveStrength;
        if (!source.primitiveValue &&
            !readNetStrength(handle, source.cursor, offset, range))
          return;
        constexpr uint16_t lowMask = (uint16_t{1} << 7) - 1;
        constexpr uint16_t highZ = uint16_t{1} << 7;
        constexpr uint16_t highMask = static_cast<uint16_t>(
            ((uint16_t{1} << 15) - 1) & ~(lowMask | highZ));
        if ((range & highZ) != 0 && (range & lowMask) != 0 &&
            (range & highMask) == 0)
          destination->value.scalar = vpiL;
        else if ((range & highZ) != 0 && (range & highMask) != 0 &&
                 (range & lowMask) == 0)
          destination->value.scalar = vpiH;
      }
      break;
    }
    case vpiRealVal:
      destination->value.real = static_cast<double>(
          width == 0 ? 0 : logicToReal(value, unknown, width, isSigned));
      break;
    case vpiBinStrVal:
      if (!formatRadixValue(handle->owner->valueStringScratch, value, unknown,
                            width, 1)) {
        setError(handle->owner, "VPI binary result exceeds host capacity",
                 vpiSystem);
        return;
      }
      destination->value.str = handle->owner->valueStringScratch.data();
      break;
    case vpiOctStrVal:
      if (!formatRadixValue(handle->owner->valueStringScratch, value, unknown,
                            width, 3)) {
        setError(handle->owner, "VPI octal result exceeds host capacity",
                 vpiSystem);
        return;
      }
      destination->value.str = handle->owner->valueStringScratch.data();
      break;
    case vpiHexStrVal:
      if (!formatRadixValue(handle->owner->valueStringScratch, value, unknown,
                            width, 4)) {
        setError(handle->owner, "VPI hexadecimal result exceeds host capacity",
                 vpiSystem);
        return;
      }
      destination->value.str = handle->owner->valueStringScratch.data();
      break;
    case vpiDecStrVal:
      if (width == 0)
        handle->owner->valueStringScratch = "0";
      else
        formatDecimalValue(handle->owner->valueStringScratch, value, unknown,
                           width, isSigned);
      destination->value.str = handle->owner->valueStringScratch.data();
      break;
    case vpiStringVal: {
      size_t byteCount = 0;
      if (width != 0 && !checkedWordCount(width, 8, byteCount)) {
        setError(handle->owner, "VPI string result exceeds host capacity",
                 vpiSystem);
        return;
      }
      handle->owner->valueStringScratch.assign(byteCount, '\0');
      for (size_t byte = 0; byte != byteCount; ++byte) {
        uint8_t character = 0;
        for (unsigned bit = 0; bit != 8; ++bit) {
          const uint64_t absolute = static_cast<uint64_t>(byte) * 8 + bit;
          if (absolute < width && logicBit(value, absolute) &&
              !logicBit(unknown, absolute))
            character |= uint8_t{1} << bit;
        }
        handle->owner->valueStringScratch[byteCount - 1 - byte] =
            character == 0 ? ' ' : static_cast<char>(character);
      }
      destination->value.str = handle->owner->valueStringScratch.data();
      break;
    }
    case vpiTimeVal:
      handle->owner->timeScratch = {};
      handle->owner->timeScratch.type = vpiSimTime;
      if (width != 0) {
        const uint64_t integral = value[0] & ~unknown[0];
        handle->owner->timeScratch.high =
            static_cast<PLI_UINT32>(integral >> 32);
        handle->owner->timeScratch.low = static_cast<PLI_UINT32>(integral);
      }
      destination->value.time = &handle->owner->timeScratch;
      break;
    case vpiStrengthVal: {
      if (width > std::numeric_limits<size_t>::max()) {
        setError(handle->owner, "VPI strength result exceeds host capacity",
                 vpiSystem);
        return;
      }
      handle->owner->strengthScratch.resize(static_cast<size_t>(width));
      const bool net = source.info.kind == TALOS_RT_DESIGN_RECORD_NET;
      for (uint64_t bit = 0; bit != width; ++bit) {
        const bool v = logicBit(value, bit);
        const bool u = logicBit(unknown, bit);
        s_vpi_strengthval &strength =
            handle->owner->strengthScratch[static_cast<size_t>(bit)];
        strength.logic = !u ? (v ? vpi1 : vpi0) : (v ? vpiZ : vpiX);
        strength.s0 = vpiStrongDrive;
        strength.s1 = vpiStrongDrive;
        if (source.primitiveValue) {
          decodeStrengthRange(source.primitiveStrength, strength.s0,
                              strength.s1);
        } else if (source.exactType == vpiNetBit && isSourceSelection(handle)) {
          uint16_t range = 0;
          if (readSelectedNetStrength(handle, source, range) != TALOS_RT_OK) {
            setError(handle->owner, "selected net bit strength is unavailable",
                     vpiNotice);
            return;
          }
          decodeStrengthRange(range, strength.s0, strength.s1);
        } else if (net) {
          uint16_t range = 0;
          const uint64_t base = source.form == VPIObjectForm::Indexed
                                    ? source.selectionBitOffset
                                    : 0;
          if (bit > UINT64_MAX - base) {
            setError(handle->owner, "VPI net strength offset is out of range",
                     vpiInternal);
            return;
          }
          const uint64_t offset = base + bit;
          if (!readNetStrength(handle, source.cursor, offset, range))
            return;
          decodeStrengthRange(range, strength.s0, strength.s1);
        }
      }
      destination->value.strength = handle->owner->strengthScratch.data();
      break;
    }
    default:
      setError(handle->owner, "unsupported VPI read format", vpiInternal);
      break;
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(handle->owner, "VPI value result is out of memory", vpiSystem);
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not convert VPI value", vpiInternal);
  }
}

extern "C" TALOS_VPI_EXPORT void vpi_get_time(vpiHandle opaque,
                                              p_vpi_time destination) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return;
  if (!destination) {
    setError(state, "VPI time destination is null");
    return;
  }

  int32_t unit = 0;
  int32_t precision = 0;
  if (!globalTimeExponent(state, precision))
    return;
  unit = precision;
  uint64_t ticks = state->context->schedulerTime;
  if (opaque) {
    __vpiHandle *handle = findHandle(opaque);
    if (!handle)
      return;
    if (handle->kind == VPIHandleKind::TimeQueue) {
      ticks = handle->cursor.offset;
    } else if (handle->kind == VPIHandleKind::Object) {
      if (!allowProtectedSource(handle, "vpi_get_time"))
        return;
      auto scope = timeScopeFor(handle);
      if (!scope) {
        setError(state, "VPI object timescale metadata is unavailable",
                 vpiNotice);
        return;
      }
      unit = scope->timeUnit;
    } else {
      setError(state, "VPI handle does not have simulation time", vpiNotice);
      return;
    }
  }

  switch (destination->type) {
  case vpiSimTime:
    destination->high = static_cast<PLI_UINT32>(ticks >> 32);
    destination->low = static_cast<PLI_UINT32>(ticks);
    destination->real = 0.0;
    return;
  case vpiScaledRealTime:
    destination->high = 0;
    destination->low = 0;
    destination->real = static_cast<double>(
        static_cast<long double>(ticks) *
        std::pow(10.0L, static_cast<long double>(precision - unit)));
    return;
  case vpiSuppressTime:
    destination->high = 0;
    destination->low = 0;
    destination->real = 0.0;
    return;
  default:
    setError(state, "unsupported VPI time format");
    return;
  }
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_put_value(vpiHandle opaque,
                                                    p_vpi_value source,
                                                    p_vpi_time time,
                                                    PLI_INT32 flags) {
  VPICallScope vpiCallScope;
  if (rejectCompiletfMutation(
          currentState(),
          "vpi_put_value is not available while compiletf runs, before "
          "cbEndOfCompile"))
    return nullptr;
  // IEEE 1800-2023 38.34: vpiReturnEvent asks for the event a delay mode
  // schedules; "If the bit mask is not used, or if no delay is used, or if an
  // event is not scheduled, the return value shall be NULL."
  const bool returnEvent = (flags & vpiReturnEvent) != 0;
  flags &= ~vpiReturnEvent;
  if (flags == vpiCancelEvent) {
    cancelScheduledPut(opaque);
    return nullptr;
  }
  __vpiHandle *handle = validate(opaque);
  if (!handle)
    return nullptr;
  const bool delayed = flags == vpiInertialDelay ||
                       flags == vpiTransportDelay ||
                       flags == vpiPureTransportDelay;
  if (!delayed && flags != vpiNoDelay && flags != vpiForceFlag &&
      flags != vpiReleaseFlag) {
    setError(handle->owner, "unknown vpi_put_value flags");
    return nullptr;
  }
  if (!allowProtectedSource(handle, "vpi_put_value") ||
      rejectUnavailableVariableValue(handle))
    return nullptr;
  talos_rt_design_info_v1 localInfo{};
  if (frameLocalInfo(handle, localInfo)) {
    setError(handle->owner, "automatic frame variable writes are unavailable",
             vpiNotice);
    return nullptr;
  }
  if (handle->form == VPIObjectForm::SnapshotValue) {
    setError(handle->owner, "mailbox message snapshots are read-only",
             vpiNotice);
    return nullptr;
  }
  talos_rt_context *context = handle->owner->context;
  if (!context->execution ||
      (context->execution->flags & TALOS_RT_EXECUTION_VPI_WRITE) == 0) {
    setError(handle->owner, "VPI mutation requires --vpi=full");
    return nullptr;
  }
  // A put with a delay mode may target a later time slot
  // (scheduledPutDueTime).
  if (!delayed && handle->owner->activeTimeReason == cbReadOnlySynch) {
    setError(handle->owner, "VPI writes are forbidden in the Postponed region");
    return nullptr;
  }
  VPIClassMemberBinding member{};
  bool classMember = talos_rt_cached_vpi_class_member(context, handle->cursor,
                                                      &member) == TALOS_RT_OK;
  if (handle->classDefinitionOrigin ||
      (classMember &&
       (member.isMethod || (!member.isStatic && !handle->dynamicObject)))) {
    setError(handle->owner, "class member has no writable actual", vpiNotice);
    return nullptr;
  }
  const PLI_INT32 writtenType = vpiTypeForHandle(handle);
  if (writtenType == vpiNamedEvent && delayed) {
    // A class object's event field could be reclaimed before the toggle.
    if (handle->dynamicObject) {
      setError(handle->owner,
               "a class object's named event takes vpiNoDelay puts only",
               vpiNotice);
      return nullptr;
    }
    VPIScheduledPut put;
    if (!scheduledPutDueTime(handle, time, put.dueTime))
      return nullptr;
    put.target.storage = handle->cursor.offset;
    put.target.namedEvent = true;
    TALOS_RT_TRY { put.object = *handle; }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI scheduled event is out of memory",
               vpiSystem);
      return nullptr;
    }
    return schedulePut(handle->owner, flags, std::move(put), returnEvent);
  }
  if (writtenType == vpiNamedEvent)
    return triggerNamedEvent(handle, flags);
  // IEEE 1800-2023 37.17 detail 11, 37.26 detail 1: an object without a value
  // property cannot be written any more than read. Whole dynamic arrays,
  // queues, associative arrays and class variables are such objects; their
  // storage holds a managed reference that a value must never overwrite.
  const auto *policy =
      talos::reflection::findVPIValuePolicy(static_cast<uint32_t>(writtenType));
  if (writtenType == vpiUndefined || !policy) {
    setError(handle->owner, "vpi_put_value is not defined for this VPI object",
             vpiNotice);
    return nullptr;
  }
  VPIExpressionInfo selectionExpression{};
  const bool sourceSelection = isSourceSelection(handle, &selectionExpression);
  const bool selection =
      handle->form == VPIObjectForm::Indexed || sourceSelection;
  talos_rt_design_info_v1 info{};
  if (!infoFor(handle, info) || info.kind == TALOS_RT_DESIGN_RECORD_DRIVER) {
    setError(handle->owner, "VPI driver writes are not supported");
    return nullptr;
  }
  // VPI force and release use the procedural target rules (IEEE 1800-2023
  // 38.34, lrm-2023.txt:73601-73603,73617-73618). A selected target must
  // be a constant bit or part select of a vector net or a word of a net
  // array (10.6.2, lrm-2023.txt:16466-16468).
  const bool forceOrRelease = flags == vpiForceFlag || flags == vpiReleaseFlag;
  constexpr const char *forceSelectionNotice =
      "VPI force and release of selections require a constant net select "
      "(IEEE 1800-2023 10.6.2, 38.34)";
  if (forceOrRelease &&
      (writtenType == vpiVarSelect ||
       (sourceSelection && !selectionExpression.constantSelect) ||
       (selection && (classMember || handle->dynamicObject)) ||
       (info.kind == TALOS_RT_DESIGN_RECORD_STORAGE &&
        (selection || isIndexedArrayMember(handle))))) {
    setError(handle->owner, forceSelectionNotice, vpiNotice);
    return nullptr;
  }
  if (selection && (classMember || handle->dynamicObject)) {
    setError(handle->owner,
             "writes to a selection of a class member are not supported",
             vpiNotice);
    return nullptr;
  }
  if (selection && selectsTaggedUnionMember(handle)) {
    setError(handle->owner, "writes to a tagged union member are not supported",
             vpiNotice);
    return nullptr;
  }
  talos_rt_design_type_info_v1 writtenShape{};
  const bool hasWrittenShape =
      info.type_offset != 0 &&
      talos_rt_cached_design_type_info(context, {info.type_offset},
                                       &writtenShape) == TALOS_RT_OK;
  if (hasWrittenShape && isWholeUnpackedAggregate(writtenShape)) {
    setError(handle->owner,
             "vpi_put_value is not defined for a whole unpacked aggregate",
             vpiNotice);
    return nullptr;
  }
  auto storage =
      classMember && member.isStatic ? member.backingStorage : handle->cursor;
  uint64_t selectionOffset = selection ? handle->selectionBitOffset : 0;
  if (selection) {
    // Indexed object handles already carry their root and offset. Expression
    // handles carry the select recipe; resolve its indices at put time.
    VPISelectedSpan span{};
    if (sourceSelection) {
      VPIValueSource expression{};
      if (!valueSourceFor(handle, *policy, expression) ||
          selectedObjectSpan(handle, expression, info.bit_width,
                             /*forwardScalarConcat=*/false,
                             span) != TALOS_RT_OK) {
        setError(handle->owner, "VPI select has no writable span", vpiNotice);
        return nullptr;
      }
      storage = span.cursor;
      selectionOffset = span.offset;
    } else if (talos_rt_cached_design_info(context, storage, &span.info) !=
               TALOS_RT_OK) {
      setError(handle->owner, "VPI select has no writable root", vpiNotice);
      return nullptr;
    }
    if (forceOrRelease &&
        (span.info.kind != TALOS_RT_DESIGN_RECORD_NET ||
         std::any_of(handle->selectionSteps.begin(), handle->selectionSteps.end(),
                     [](const VPISelectionStep &step) {
                       return step.memberSelection;
                     }))) {
      setError(handle->owner, forceSelectionNotice, vpiNotice);
      return nullptr;
    }
    if (!(span.info.capabilities & TALOS_RT_DESIGN_CAP_WRITE)) {
      reportWriteFailure(handle->owner, span.info, TALOS_RT_PERMISSION_DENIED);
      return nullptr;
    }
    // IEEE 1800-2023 38.34 (lrm-2023.txt:73554-73556).
    VPIFixedPropertyValue netType{};
    if (span.info.kind == TALOS_RT_DESIGN_RECORD_NET &&
        talos_rt_cached_vpi_fixed_property(context, storage, vpiNetType,
                                           &netType) == TALOS_RT_OK &&
        netType.payload == vpiNettypeNet) {
      setError(handle->owner, "VPI cannot write a select of a user-defined net",
               vpiNotice);
      return nullptr;
    }
  }
  if (writtenType == vpiStringVar) {
    if ((classMember && !member.isStatic) ||
        std::any_of(handle->selectionSteps.begin(),
                    handle->selectionSteps.end(),
                    [](const VPISelectionStep &step) {
                      return step.managedContainer;
                    })) {
      setError(handle->owner,
               "VPI string writes require a statically backed variable",
               vpiNotice);
      return nullptr;
    }
    if (!delayed && flags != vpiNoDelay) {
      setError(handle->owner, "VPI string force and release are unsupported",
               vpiNotice);
      return nullptr;
    }
    if (!source || source->format != vpiStringVal || !source->value.str) {
      setError(handle->owner, "VPI string writes require a vpiStringVal value");
      return nullptr;
    }
    if (!delayed) {
      writeStringValue(handle, storage, info, selectionOffset,
                       source->value.str);
      return nullptr;
    }
    VPIScheduledPut put;
    if (!scheduledPutDueTime(handle, time, put.dueTime))
      return nullptr;
    put.target.storage = storage.offset;
    put.target.selection = selection;
    put.target.bitOffset = selectionOffset;
    put.target.bitWidth = info.bit_width;
    put.storage = storage;
    put.info = info;
    TALOS_RT_TRY {
      put.object = *handle;
      put.stringValue.emplace(source->value.str);
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI scheduled event is out of memory", vpiSystem);
      return nullptr;
    }
    return schedulePut(handle->owner, flags, std::move(put), returnEvent);
  }
  if (classMember && !member.isStatic && flags != vpiNoDelay) {
    setError(handle->owner, "class member writes require vpiNoDelay",
             vpiNotice);
    return nullptr;
  }
  if (flags == vpiReleaseFlag) {
    ContextTransaction transaction(context);
    {
      ContextMutexLock lock(context);
      if (!prepareVPIMutationUnlocked(handle->owner))
        return nullptr;
    }
    auto status = selection ? talos_rt_release_design_slice(context, storage,
                                                            selectionOffset,
                                                            info.bit_width)
                            : talos_rt_v1_design_release(context, storage);
    if (status != TALOS_RT_OK)
      setError(handle->owner, "VPI release failed");
    else if (source)
      // IEEE 1800-2023 38.34: release returns the object's resolved value.
      vpi_get_value(opaque, source);
    return nullptr;
  }
  uint64_t dueTime = 0;
  if (delayed && !scheduledPutDueTime(handle, time, dueTime))
    return nullptr;
  // A pooled pair reuses its capacity: no allocation per write.
  struct WriteScratchLease {
    VPIState *state;
    size_t index;
    ~WriteScratchLease() { --state->writeValueScratchInUse; }
  };
  VPIState *writer = handle->owner;
  TALOS_RT_TRY {
    if (writer->writeValueScratchInUse == writer->writeValueScratch.size())
      writer->writeValueScratch.emplace_back();
  }
  TALOS_RT_CATCH_ALL {
    setError(writer, "VPI write buffer is out of memory", vpiSystem);
    return nullptr;
  }
  WriteScratchLease scratchLease{writer, writer->writeValueScratchInUse++};
  std::vector<uint64_t> &value =
      writer->writeValueScratch[scratchLease.index].first;
  std::vector<uint64_t> &unknown =
      writer->writeValueScratch[scratchLease.index].second;
  if (!decodeValue(handle, source, info.bit_width, writtenType, value, unknown))
    return nullptr;
  // IEEE 1800-2023 6.11.2: a value converted to 2-state has its unknown and
  // high-impedance bits converted to 0. That holds for a 2-state object (or a
  // 2-state element or member inside a 4-state variable) and, since declared
  // VPI types keep their four-state identity in --two-state, for every write
  // into a two-state run's value-only storage.
  if (context->twoState() ||
      (hasWrittenShape &&
       (writtenShape.flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) == 0))
    for (size_t word = 0; word != value.size(); ++word) {
      value[word] &= ~unknown[word];
      unknown[word] = 0;
    }
  if (classMember && !member.isStatic) {
    ContextTransaction transaction(context);
    ManagedExecutionScope managed(context);
    ManagedObjectLease lease;
    if (managed.getStatus() != TALOS_RT_OK || !managed.getLane() ||
        talos_rt_managed_object_acquire(
            managed.getLane(), handle->dynamicObject, TALOS_RT_MANAGED_CLASS,
            &lease) != TALOS_RT_OK ||
        talos_rt_v1_object_id(handle->dynamicObject) !=
            handle->dynamicIdentity) {
      setError(handle->owner, "class member receiver is invalid");
      return nullptr;
    }
    const auto *descriptor =
        talos_rt_managed_object_class_descriptor(handle->dynamicObject);
    while (descriptor && descriptor->class_id != member.classID)
      descriptor = descriptor->base;
    talos_rt_design_type_info_v1 type{};
    if (!descriptor || talos_rt_cached_design_type_info(
                           context, {info.type_offset}, &type) != TALOS_RT_OK) {
      setError(handle->owner, "class member layout is invalid", vpiInternal);
      return nullptr;
    }
    const uint64_t bytes = info.bit_width / 8 + (info.bit_width % 8 != 0);
    const bool fourState = (type.flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
    // The public write entry points acquire the object lock and notify field
    // observers. Release our validation lease before entering them; the active
    // GC lane continues to protect the receiver.
    talos_rt_managed_object_release(&lease);
    {
      ContextMutexLock lock(context);
      if (!prepareVPIMutationUnlocked(handle->owner))
        return nullptr;
    }
    talos_rt_status status =
        fourState
            ? talos_rt_v1_object_write_planes(handle->dynamicObject,
                                              member.byteOffset, value.data(),
                                              unknown.data(), bytes)
            : talos_rt_v1_object_write(handle->dynamicObject, member.byteOffset,
                                       value.data(), bytes);
    if (status != TALOS_RT_OK)
      setError(handle->owner, "VPI class member write failed");
    return nullptr;
  }
  if (delayed) {
    VPIScheduledPut put;
    put.dueTime = dueTime;
    put.target.storage = storage.offset;
    put.target.selection = selection;
    put.target.bitOffset = selectionOffset;
    put.target.bitWidth = info.bit_width;
    put.storage = storage;
    put.info = info;
    TALOS_RT_TRY {
      put.object = *handle;
      put.value = value;
      put.unknown = unknown;
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI scheduled event is out of memory",
               vpiSystem);
      return nullptr;
    }
    return schedulePut(handle->owner, flags, std::move(put), returnEvent);
  }
  writeDecodedValue(handle, storage, info, selection, selectionOffset,
                    value.data(), unknown.data(), flags);
  return nullptr;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_compare_objects(vpiHandle first,
                                                          vpiHandle second) {
  VPICallScope vpiCallScope;
  __vpiHandle *left = findHandle(first);
  __vpiHandle *right = findHandle(second);
  if (!left || !right || left->kind != right->kind)
    return 0;
  if (left->kind == VPIHandleKind::Callback ||
      left->kind == VPIHandleKind::ScheduledEvent ||
      left->kind == VPIHandleKind::SystemTf ||
      left->kind == VPIHandleKind::TimeQueue)
    return left->form == right->form &&
           left->cursor.offset == right->cursor.offset;
  if (left->kind == VPIHandleKind::InterModPath)
    return left->interModPathEndpoints.size() ==
               right->interModPathEndpoints.size() &&
           std::equal(left->interModPathEndpoints.begin(),
                      left->interModPathEndpoints.end(),
                      right->interModPathEndpoints.begin(),
                      sameInterModPathEndpoint);
  if (left->kind != VPIHandleKind::Object) {
    setError(left->owner, "VPI handle kind does not denote an object");
    return 0;
  }
  if (left->form == VPIObjectForm::ContAssignBit ||
      right->form == VPIObjectForm::ContAssignBit)
    return left->owner == right->owner && left->form == right->form &&
           left->cursor.offset == right->cursor.offset &&
           left->assignmentOffset == right->assignmentOffset;
  if (left->form == VPIObjectForm::SnapshotValue ||
      right->form == VPIObjectForm::SnapshotValue)
    return left->form == right->form &&
           (left->snapshot == right->snapshot ||
            (left->snapshot->bitSelection && right->snapshot->bitSelection &&
             left->snapshot->parent == right->snapshot->parent &&
             left->snapshot->bitIndex == right->snapshot->bitIndex));
  if (left->form == VPIObjectForm::Frame || right->form == VPIObjectForm::Frame)
    return left->form == right->form &&
           left->frameActivation == right->frameActivation;
  if (left->form == VPIObjectForm::Thread ||
      right->form == VPIObjectForm::Thread)
    return left->form == right->form &&
           left->logicalProcess == right->logicalProcess;
  if (left->form == VPIObjectForm::ClassObject ||
      right->form == VPIObjectForm::ClassObject)
    return left->form == right->form &&
           left->dynamicIdentity == right->dynamicIdentity;
  if (isSourceSelection(left) || isSourceSelection(right)) {
    VPISelectedObjectIdentity a{}, b{};
    return left->owner == right->owner && selectedObjectIdentity(left, a) &&
           selectedObjectIdentity(right, b) && a == b;
  }
  if (left->dynamicIdentity != right->dynamicIdentity ||
      left->frameActivation != right->frameActivation ||
      left->localDeclarationID != right->localDeclarationID)
    return 0;
  bool sameDeclaration = left->cursor.offset == right->cursor.offset;
  if (!sameDeclaration) {
    VPIClassMemberBinding a{}, b{};
    if (talos_rt_cached_vpi_class_member(left->owner->context, left->cursor,
                                         &a) == TALOS_RT_OK &&
        talos_rt_cached_vpi_class_member(right->owner->context, right->cursor,
                                         &b) == TALOS_RT_OK &&
        !a.isMethod && !b.isMethod && a.classID == b.classID &&
        a.isStatic == b.isStatic)
      sameDeclaration =
          a.isStatic ? a.backingStorage.offset == b.backingStorage.offset &&
                           a.staticEventID == b.staticEventID
                     : a.byteOffset == b.byteOffset;
  }
  bool sameSelection =
      left->selectionRootType == right->selectionRootType &&
      left->selectionAccessKind == right->selectionAccessKind &&
      left->selectionBitOffset == right->selectionBitOffset &&
      left->liveArrayRange == right->liveArrayRange &&
      left->selectionSteps.size() == right->selectionSteps.size() &&
      std::equal(
          left->selectionSteps.begin(), left->selectionSteps.end(),
          right->selectionSteps.begin(),
          [](const VPISelectionStep &a, const VPISelectionStep &b) {
            return a.physicalType.offset == b.physicalType.offset &&
                   a.semanticType.offset == b.semanticType.offset &&
                   a.bitOffset == b.bitOffset && a.bitWidth == b.bitWidth &&
                   a.index == b.index &&
                   a.selectionOrdinal == b.selectionOrdinal &&
                   a.exactVpiType == b.exactVpiType &&
                   a.memberSemanticParent.offset ==
                       b.memberSemanticParent.offset &&
                   a.packed == b.packed &&
                   a.arrayDimension == b.arrayDimension &&
                   a.memberSelection == b.memberSelection &&
                   a.aggregateBoundary == b.aggregateBoundary &&
                   a.suppressSemanticDimension == b.suppressSemanticDimension &&
                   a.managedContainer == b.managedContainer &&
                   sameAssociativeSelection(a.associativeKey, b.associativeKey);
          });
  return left->form == right->form && sameDeclaration &&
         left->semanticCursor.offset == right->semanticCursor.offset &&
         left->semanticEdge == right->semanticEdge &&
         left->suppressSemanticAlias == right->suppressSemanticAlias &&
         left->suppressSemanticDimension == right->suppressSemanticDimension &&
         left->integralValue == right->integralValue && sameSelection;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_release_handle(vpiHandle opaque) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  const uintptr_t token = reinterpret_cast<uintptr_t>(opaque);
  if (!state || !token) {
    setError(state, "VPI handle was already released or is invalid");
    return 0;
  }
  auto found = state->handles.find(token);
  if (found == state->handles.end() || found->second->owner != state) {
    setError(state, "VPI handle was already released or is invalid");
    return 0;
  }
  if ((found->second->dynamicObject || hasThreadLifetime(*found->second)) &&
      !findHandle(opaque))
    return 0;
  if (found->second->kind == VPIHandleKind::Callback) {
    bool live = true;
    if (found->second->form == VPIObjectForm::ValueChangeCallback) {
      auto *record = state->valueChanges.find(found->second->cursor.offset);
      live = record != nullptr;
      if (record) {
        auto &aliases = record->aliasTokens;
        aliases.erase(std::remove(aliases.begin(), aliases.end(), token),
                      aliases.end());
      }
    } else if (auto record =
                   state->callbacks.find(found->second->cursor.offset);
               record != state->callbacks.end()) {
      if (record->second.primaryToken == token)
        record->second.primaryToken = 0;
      else {
        auto &aliases = record->second.aliasTokens;
        aliases.erase(std::remove(aliases.begin(), aliases.end(), token),
                      aliases.end());
      }
    }
    state->handles.recycleCallback(token);
    if (!live) {
      setError(state, "VPI callback registration no longer exists");
      return 0;
    }
  } else
    state->handles.erase(found);
  return 1;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_free_object(vpiHandle object) {
  return vpi_release_handle(object);
}

extern "C" TALOS_VPI_EXPORT PLI_INT32
vpi_chk_error(p_vpi_error_info destination) {
  VPIState *state = currentState();
  std::optional<ActingThread> acting;
  if (!state && (state = claimWaitingState()))
    acting.emplace(state);
  if (!state || state->errorLevel == 0)
    return 0;
  int level = state->errorLevel;
  if (destination) {
    *destination = {};
    destination->state =
        state->phase == VPIPhase::CompilingSystemTasks ? vpiCompile : vpiRun;
    destination->level = level;
    destination->message = state->errorMessage.data();
    destination->product = const_cast<char *>("talos");
    destination->code = state->errorCode.data();
  }
  return level;
}

namespace {

constexpr PLI_UINT32 vpiFileDescriptorBit = PLI_UINT32{1} << 31;

struct MCDFileID {
  uint64_t volume;
  std::array<uint64_t, 2> index;

  bool hasFileIndex() const { return index[0] || index[1]; }
  bool operator==(const MCDFileID &other) const {
    return volume == other.volume && index == other.index;
  }
};

// A provider can expose a file without supplying an index. Resolve the two
// existing pathnames so dot components and symlinks follow filesystem rules.
bool sameMCDPath(std::string_view left, std::string_view right) noexcept {
  if (left == right)
    return true;
  TALOS_RT_TRY {
    std::error_code error;
    auto first = std::filesystem::canonical(left, error);
    if (error)
      return false;
    auto second = std::filesystem::canonical(right, error);
    return !error && first == second;
  }
  TALOS_RT_CATCH_ALL { return false; }
}

#if defined(_WIN32)
std::optional<MCDFileID> mcdFileID(HANDLE handle) {
  if (handle == INVALID_HANDLE_VALUE)
    return std::nullopt;
  // ReFS needs all 128 bits to distinguish files on the same volume.
  FILE_ID_INFO info{};
  if (GetFileInformationByHandleEx(handle, FileIdInfo, &info, sizeof(info))) {
    MCDFileID id{info.VolumeSerialNumber, {}};
    static_assert(sizeof(id.index) == sizeof(info.FileId.Identifier));
    std::memcpy(id.index.data(), info.FileId.Identifier, sizeof(id.index));
    return id;
  }
  DWORD error = GetLastError();
  if (error != ERROR_NOT_SUPPORTED && error != ERROR_INVALID_PARAMETER &&
      error != ERROR_INVALID_FUNCTION)
    return std::nullopt;
  BY_HANDLE_FILE_INFORMATION legacy{};
  if (!GetFileInformationByHandle(handle, &legacy))
    return std::nullopt;
  uint64_t index =
      (uint64_t{legacy.nFileIndexHigh} << 32) | legacy.nFileIndexLow;
  return MCDFileID{legacy.dwVolumeSerialNumber, {index, 0}};
}

std::optional<MCDFileID> mcdFileID(const char *path) {
  HANDLE file =
      CreateFileA(path, FILE_READ_ATTRIBUTES,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    DWORD error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
      return std::nullopt;
    return MCDFileID{};
  }
  auto id = mcdFileID(file);
  CloseHandle(file);
  return id.value_or(MCDFileID{});
}

std::optional<MCDFileID> mcdFileID(FILE *stream) {
  return mcdFileID(reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stream))));
}
#else
std::optional<MCDFileID> mcdFileID(const char *path) {
  struct stat info;
  if (::stat(path, &info) != 0) {
    if (errno == ENOENT || errno == ENOTDIR)
      return std::nullopt;
    return MCDFileID{};
  }
  return MCDFileID{static_cast<uint64_t>(info.st_dev),
                   {static_cast<uint64_t>(info.st_ino), 0}};
}

std::optional<MCDFileID> mcdFileID(FILE *stream) {
  struct stat info;
  if (::fstat(fileno(stream), &info) != 0)
    return std::nullopt;
  return MCDFileID{static_cast<uint64_t>(info.st_dev),
                   {static_cast<uint64_t>(info.st_ino), 0}};
}
#endif

// Bit zero of the mask selects both stdout and the active log.
// Keep the streams locked through the operation so an SV close cannot
// invalidate a FILE between checking the descriptor and using it.
template <typename Action>
PLI_INT32 visitMCDOutputs(VPIState *state, PLI_UINT32 mcd, bool flush,
                          Action action) {
  if (!mcd || (mcd & vpiFileDescriptorBit)) {
    setError(state, "expected a VPI multichannel output descriptor");
    return EOF;
  }
  ContextMutexLock lock(state->context);
  auto &channels = state->context->mcd;
  bool log = (mcd & 1) && state->context->logFile &&
             (flush || !state->context->logPaused);
  bool broadcast = log || (mcd & (mcd - 1));
  bool failed = false;
  int result = 0;
  auto visit = [&](FILE *stream) {
    if (!stream || (result = action(stream, broadcast)) < 0)
      failed = true;
  };
  for (size_t bit = 0; bit < channels.size(); ++bit)
    if (mcd & (PLI_UINT32{1} << bit))
      visit(channels[bit].stream);
  if (log)
    visit(state->context->logFile);
  if (failed) {
    setError(state, "could not write or flush a VPI output channel");
    return EOF;
  }
  return result;
}

using MCDText = std::unique_ptr<char, decltype(&std::free)>;

// Render a broadcast once because %n can change the data formatted by %s.
// Every selected channel must receive the same bytes.
int formatMCDBroadcast(MCDText &text, const char *format, va_list arguments) {
#if defined(_WIN32)
  // An enabled %n needs a single pass on Windows too. Open exclusively in
  // the user's temporary directory and have the CRT delete the file on close.
  wchar_t name[L_tmpnam_s];
  if (_wtmpnam_s(name, L_tmpnam_s) != 0)
    return EOF;
  FILE *buffer = _wfopen(name, L"w+bxTDN");
#else
  char *bytes = nullptr;
  size_t size = 0;
  FILE *buffer = open_memstream(&bytes, &size);
#endif
  if (!buffer)
    return EOF;
  va_list copy;
  va_copy(copy, arguments);
  int count = std::vfprintf(buffer, format, copy);
  va_end(copy);
#if defined(_WIN32)
  if (count > 0) {
    size_t size = static_cast<size_t>(count);
    text.reset(static_cast<char *>(std::malloc(size)));
    if (!text || std::fseek(buffer, 0, SEEK_SET) != 0 ||
        std::fread(text.get(), 1, size, buffer) != size)
      count = EOF;
  }
#endif
  if (std::fclose(buffer) != 0)
    count = EOF;
#if !defined(_WIN32)
  text.reset(bytes);
  if (count >= 0 &&
      (static_cast<size_t>(count) != size || (count > 0 && !text)))
    return EOF;
#endif
  return count;
}

} // namespace

extern "C" TALOS_VPI_EXPORT PLI_UINT32 vpi_mcd_open(PLI_BYTE8 *fileName) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return 0;
  if (!fileName || !*fileName) {
    setError(state, "VPI file name is missing");
    return 0;
  }
  std::string_view name(fileName);
  ContextMutexLock lock(state->context);
  // 38.27 preserves the descriptor of a file already open through $fopen,
  // including its FD tag. Match the open file even through a pathname alias.
  if (auto id = mcdFileID(fileName)) {
    auto matches = [&](const FileEntry &entry) {
      if (!entry.stream)
        return false;
      if (id->hasFileIndex()) {
        auto openID = mcdFileID(entry.stream);
        if (openID && openID->hasFileIndex())
          return *openID == *id;
      }
      return sameMCDPath(entry.name, name);
    };
    for (size_t bit = 1; bit < state->context->mcd.size(); ++bit)
      if (matches(state->context->mcd[bit]))
        return PLI_UINT32{1} << bit;
    for (size_t index = 3; index < state->context->files.size(); ++index)
      if (matches(state->context->files[index]))
        return vpiFileDescriptorBit | static_cast<PLI_UINT32>(index);
  }
  uint32_t descriptor = 0;
  if (talos_rt_v1_file_open_mcd(state->context, name.data(), name.size(),
                                &descriptor) != TALOS_RT_OK)
    setError(state, "could not open VPI output file");
  return descriptor;
}

extern "C" TALOS_VPI_EXPORT PLI_UINT32 vpi_mcd_close(PLI_UINT32 descriptor) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return descriptor;
  talos_rt_context *context = state->context;
  ContextMutexLock lock(context);
  PLI_UINT32 unclosed = 0;
  bool closeError = false;
  auto closeOne = [&](PLI_UINT32 selected, const FileEntry &file) {
    // Preserve the live descriptor if buffered output could not be flushed.
    if (!file.stream ||
        (file.writable &&
         talos_rt_v1_file_flush(context, selected) != TALOS_RT_OK)) {
      unclosed |= selected;
      return;
    }
    if (talos_rt_v1_file_close(context, selected) != TALOS_RT_OK) {
      closeError = true;
      // fclose can report an error after consuming the stream. Only a slot
      // that still owns its stream can be retried by the caller.
      if (file.stream)
        unclosed |= selected;
    }
  };
  if (descriptor & vpiFileDescriptorBit) {
    size_t index = descriptor & ~vpiFileDescriptorBit;
    if (index < 3 || index >= context->files.size())
      unclosed = descriptor;
    else
      closeOne(descriptor, context->files[index]);
  } else {
    // 38.24 returns exactly the unclosed bits, including reserved channel 1.
    unclosed = descriptor & 1;
    for (size_t bit = 1; bit < context->mcd.size(); ++bit) {
      PLI_UINT32 channel = PLI_UINT32{1} << bit;
      if (descriptor & channel)
        closeOne(channel, context->mcd[bit]);
    }
  }
  if (unclosed || closeError)
    setError(state, "error closing one or more VPI file channels");
  return unclosed;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_mcd_flush(PLI_UINT32 mcd) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return EOF;
  return visitMCDOutputs(state, mcd, /*flush=*/true, [](FILE *stream, bool) {
    return std::fflush(stream);
  });
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_mcd_vprintf(PLI_UINT32 mcd,
                                                      PLI_BYTE8 *format,
                                                      va_list arguments) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return EOF;
  if (!format) {
    setError(state, "VPI output format is null");
    return EOF;
  }
  MCDText text(nullptr, &std::free);
  int length = 0;
  bool formatted = false;
  return visitMCDOutputs(
      state, mcd, /*flush=*/false, [&](FILE *stream, bool broadcast) {
#if defined(_WIN32)
        broadcast =
            broadcast && _get_printf_count_output() && std::strchr(format, 'n');
#endif
        if (broadcast) {
          if (!formatted) {
            formatted = true;
            length = formatMCDBroadcast(text, format, arguments);
          }
          if (length <= 0)
            return length;
          size_t size = static_cast<size_t>(length);
          return std::fwrite(text.get(), 1, size, stream) == size ? length
                                                                  : EOF;
        }
        va_list copy;
        va_copy(copy, arguments);
        int count = std::vfprintf(stream, format, copy);
        va_end(copy);
        return count;
      });
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_mcd_printf(PLI_UINT32 mcd,
                                                     PLI_BYTE8 *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  int result = vpi_mcd_vprintf(mcd, format, arguments);
  va_end(arguments);
  return result;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_vprintf(PLI_BYTE8 *format,
                                                  va_list arguments) {
  return vpi_mcd_vprintf(1, format, arguments);
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_printf(PLI_BYTE8 *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  int result = vpi_vprintf(format, arguments);
  va_end(arguments);
  return result;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_flush(void) {
  VPICallScope vpiCallScope;
  return requireState() ? std::fflush(nullptr) : -1;
}

extern "C" TALOS_VPI_EXPORT void *vpi_get_userdata(vpiHandle opaque) {
  VPICallScope vpiCallScope;
  __vpiHandle *handle = validate(opaque);
  // IEEE 1800-2023 38.14: the data stored on a system task call, whichever
  // handle to that call the application holds.
  if (auto *site = userTaskForHandle(handle))
    return site->userData;
  return handle ? handle->userData : nullptr;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_put_userdata(vpiHandle opaque,
                                                       void *data) {
  VPICallScope vpiCallScope;
  __vpiHandle *handle = validate(opaque);
  if (!handle)
    return 0;
  if (auto *site = userTaskForHandle(handle))
    site->userData = data;
  else
    handle->userData = data;
  return 1;
}

static vpiHandle registerCallback(VPIState *state, p_cb_data callbackData);

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_register_cb(p_cb_data callbackData) {
  VPICallScope vpiCallScope;
  VPIState *state = currentState();
  if (!state || !callbackData || !callbackData->cb_rtn) {
    setError(state, "VPI callback registration requires data and a routine");
    return nullptr;
  }
  vpiHandle handle = registerCallback(state, callbackData);
  // The routine of an admitted registration may run while generated writers
  // run, unless it runs only before or after the simulation run, or at
  // elaboration (IEEE 1800-2023 38.36.3).
  if (handle && !isLifecycleReason(callbackData->reason) &&
      callbackData->reason != cbUnresolvedSystf) {
    ContextMutexLock lock(state->context);
    talos_rt_vpi_applications_may_run_unlocked(state->context);
  }
  return handle;
}

static vpiHandle registerCallback(VPIState *state, p_cb_data callbackData) {
  const std::optional<uint32_t> sync = syncCallbackStage(callbackData->reason);
  const bool nextTime = callbackData->reason == cbNextSimTime;
  const bool startTime = callbackData->reason == cbAtStartOfSimTime;
  const bool timer =
      callbackData->reason == cbAfterDelay || startTime || nextTime || sync;
  const bool signal = callbackData->reason == cbSignal;
  if (!isLifecycleReason(callbackData->reason) &&
      !isErrorActionReason(callbackData->reason) &&
      !isFeatureReason(callbackData->reason) && !timer && !signal) {
    if (callbackData->reason == cbValueChange)
      return registerValueChangeCallback(state, callbackData);
    if (state->phase == VPIPhase::StartupRestricted)
      state->unsupportedStartup = true;
    setError(state, "VPI callback reason is not implemented");
    return nullptr;
  }
  ContextMutexLock lock(state->context);
  VPICallback callback{};
  callback.reason = callbackData->reason;
  callback.routine = callbackData->cb_rtn;
  callback.userData = callbackData->user_data;
  if (timer) {
    if (state->phase == VPIPhase::EndSimulation ||
        state->phase == VPIPhase::Ended) {
      setError(state, "VPI timer cannot be registered after simulation ends");
      return nullptr;
    }
    // IEEE 1800-2023 38.36.2 requires an explicit time format; copy it
    // before returning so stack registration records never escape.
    if (!callbackData->time ||
        (callbackData->time->type != vpiSimTime &&
         callbackData->time->type != vpiScaledRealTime)) {
      setError(state, "VPI timer requires simulation or scaled real time");
      return nullptr;
    }
    callback.time = *callbackData->time;
    uint64_t delay = 0;
    if (callback.time.type == vpiSimTime) {
      if (!nextTime)
        delay = (uint64_t{callback.time.high} << 32) | callback.time.low;
    } else {
      int32_t precision = 0;
      if (!globalTimeExponent(state, precision))
        return nullptr;
      int32_t unit = precision;
      if (callbackData->obj) {
        __vpiHandle *object = validate(callbackData->obj);
        if (!object)
          return nullptr;
        auto scope = timeScopeFor(object);
        if (!scope) {
          setError(state, "VPI timer object timescale is unavailable");
          return nullptr;
        }
        unit = scope->timeUnit;
      }
      callback.ticksPerUnit =
          std::pow(10.0L, static_cast<long double>(unit) - precision);
      long double ticks =
          nextTime ? 0 : std::round(callback.time.real * callback.ticksPerUnit);
      // Comparing against 2^64 avoids an overflowing conversion on targets
      // where long double has only double precision (including wasm32).
      if (!std::isfinite(ticks) || (!nextTime && callback.time.real < 0) ||
          ticks < 0 || ticks >= std::ldexp(1.0L, 64)) {
        setError(state, "VPI timer delay is outside simulation time range");
        return nullptr;
      }
      delay = static_cast<uint64_t>(ticks);
    }
    if (delay > UINT64_MAX - state->context->schedulerTime) {
      setError(state, "VPI timer deadline overflows simulation time");
      return nullptr;
    }
    if (!delay && startTime && state->phase == VPIPhase::Running &&
        state->activeTimeReason != cbAtStartOfSimTime) {
      setError(state, "current time slot has already started");
      return nullptr;
    }
    if (!delay && state->activeTimeReason == cbReadOnlySynch &&
        (callbackData->reason == cbReadWriteSynch ||
         callbackData->reason == cbAtEndOfSimTime ||
         callbackData->reason == cbNBASynch ||
         callbackData->reason == cbAfterDelay)) {
      setError(
          state,
          "cannot schedule earlier regions from read-only synchronization");
      return nullptr;
    }
    callback.dueTime = state->context->schedulerTime + delay;
  }
  if (signal) {
#if TALOS_RT_VPI_SIGNALS
    // 38.36.3: "set the index field to one of the legal signals specified by
    // the operating system"; one a handler can catch.
    // A fault signal (a bad access, an illegal instruction, a trap) would
    // run the faulting instruction again after a handler that only records
    // it, so those keep their own action.
    const PLI_INT32 number = callbackData->index;
    if (number < 1 || number > 64 || number == SIGKILL || number == SIGSTOP ||
        number == SIGSEGV || number == SIGBUS || number == SIGFPE ||
        number == SIGILL || number == SIGTRAP || number == SIGSYS) {
      setError(state, "VPI signal callback needs a signal a handler can catch "
                      "and return from");
      return nullptr;
    }
    callback.index = number;
#else
    setError(state, "VPI signal callbacks are not available on this platform");
    return nullptr;
#endif
  }
  // Lifecycle callbacks ignore obj, time, value and index (38.36.3).
  // A signal watch the record does not hold yet is undone on failure.
  bool unheldWatch = false;
  TALOS_RT_TRY {
    if (state->nextCallbackId == std::numeric_limits<uint64_t>::max()) {
      setError(state, "VPI callback identifier space is exhausted", vpiSystem);
      return nullptr;
    }
    const uint64_t id = state->nextCallbackId++;
    callback.id = id;
#if TALOS_RT_VPI_SIGNALS
    // Watched with the record, so every eraseCallback has a match.
    if (signal) {
      if (!watchSignal(state, callback.index)) {
        setError(state,
                 signalOwner.load() != state && signalOwner.load()
                     ? "VPI signals are watched by another simulation"
                     : "VPI signal handler could not be installed",
                 vpiSystem);
        return nullptr;
      }
      unheldWatch = true;
    }
#endif
    auto inserted = state->callbacks.try_emplace(id, callback);
    if (!inserted.second) {
#if TALOS_RT_VPI_SIGNALS
      if (unheldWatch)
        unwatchSignal(state, callback.index);
#endif
      setError(state, "VPI callback identifier collision", vpiInternal);
      return nullptr;
    }
    unheldWatch = false;
    // Counted with the record, so every eraseCallback has a match.
    noteCountedCallback(state, callbackData->reason, true);
    TALOS_RT_TRY {
      state->callbackOrder.push_back(id);
      if (sync)
        state->syncCallbacks.emplace(callback.dueTime, *sync, id);
      else if (nextTime) {
        state->nextTimeCallbacks.emplace(callback.dueTime, id);
        state->context->preponedSlotHooks |= kVPINextTimeSlotHook;
      } else if (timer)
        state->timeCallbacks.emplace(callback.dueTime, !startTime, id);
    }
    TALOS_RT_CATCH_ALL {
      eraseCallback(state, id);
      TALOS_RT_RETHROW;
    }
    vpiHandle result = makeCallbackHandle(state, id);
    if (!result) {
      eraseCallback(state, id);
    } else {
      if (sync)
        refreshSyncCallbackDeadline(state);
      else if (timer)
        refreshTimeCallbackDeadline(state);
      // Shared periodic execution refreshes its calendar after draining the
      // slot, including rearming from a synchronization callback. Exclusive
      // run_until takes its bound by value; an intervening foreign call must
      // return to the calendar if it introduced an earlier deadline.
      auto *context = state->context;
      if (timer && !observesRunningState(state, callbackData->reason) &&
          !context->vpiTimeCallbackActive && context->nativeScheduleRunning &&
          context->nativeSchedulePlan &&
          !(context->nativeSchedulePlan->flags &
            TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC) &&
          callback.dueTime < context->nativePeriodicRuntimeDeadline)
        context->postponedHooksDisarmed = true;
      acquireObservationDemand(state, callbackData->reason);
      inserted.first->second.ownsObservationDemand =
          observesRunningState(state, callbackData->reason);
    }
    return result;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
#if TALOS_RT_VPI_SIGNALS
    if (unheldWatch)
      unwatchSignal(state, callback.index);
#endif
    setError(state, "VPI callback registry is out of memory", vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
#if TALOS_RT_VPI_SIGNALS
    if (unheldWatch)
      unwatchSignal(state, callback.index);
#endif
    setError(state, "could not register VPI callback", vpiInternal);
    return nullptr;
  }
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_remove_cb(vpiHandle opaque) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return 0;
  const uintptr_t token = reinterpret_cast<uintptr_t>(opaque);
  auto found = token ? state->handles.find(token) : state->handles.end();
  if (!token || found == state->handles.end()) {
    setError(state, "invalid VPI callback handle");
    return 0;
  }
  return removeCallbackHandle(state, found->second.get());
}

extern "C" TALOS_VPI_EXPORT void vpi_get_cb_info(vpiHandle opaque,
                                                 p_cb_data destination) {
  VPICallScope vpiCallScope;
  if (!destination)
    return;
  *destination = {};
  __vpiHandle *handle = validate(opaque, VPIHandleKind::Callback);
  VPICallback *callback = findCallback(handle);
  if (!callback)
    return;
  destination->reason = callback->reason;
  destination->cb_rtn = callback->routine;
  destination->user_data = callback->userData;
  if (callback->reason == cbSignal)
    destination->index = callback->index;
  if (callback->reason == cbAfterDelay || callback->reason == cbNextSimTime ||
      callback->reason == cbAtStartOfSimTime ||
      syncCallbackStage(callback->reason)) {
    handle->owner->timeScratch = callback->time;
    destination->time = &handle->owner->timeScratch;
  }
  if (handle->form == VPIObjectForm::ValueChangeCallback) {
    auto &record = *handle->owner->valueChanges.find(handle->cursor.offset);
    destination->obj = valueChangeObject(handle->owner, *record.binding);
    handle->owner->timeScratch = callback->time;
    destination->time = &handle->owner->timeScratch;
    handle->owner->callbackValueScratch = {};
    handle->owner->callbackValueScratch.format = record.requestedFormat;
    destination->value = &handle->owner->callbackValueScratch;
    destination->index = callback->index;
  }
}

extern "C" TALOS_VPI_EXPORT void
vpi_get_systf_info(vpiHandle opaque, p_vpi_systf_data destination) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (destination)
    *destination = {};
  if (!state)
    return;
  if (!destination) {
    setError(state, "VPI system task/function info destination is null");
    return;
  }
  __vpiHandle *handle = validate(opaque, VPIHandleKind::SystemTf);
  VPISystemTf *systemTf = findSystemTf(handle);
  if (!systemTf) {
    if (handle)
      setError(state, "VPI system task/function registration is unavailable",
               vpiInternal);
    return;
  }
  destination->type = systemTf->type;
  destination->sysfunctype = systemTf->sysfunctype;
  destination->tfname = reinterpret_cast<PLI_BYTE8 *>(systemTf->name.data());
  destination->calltf = systemTf->calltf;
  destination->compiletf = systemTf->compiletf;
  destination->sizetf = systemTf->sizetf;
  destination->user_data = systemTf->userData;
}

extern "C" TALOS_VPI_EXPORT vpiHandle
vpi_register_systf(p_vpi_systf_data registration) {
  VPICallScope vpiCallScope;
  VPIState *state = currentState();
  if (!state || !registration) {
    setError(state, "VPI system task/function registration requires data");
    return nullptr;
  }
  if (state->phase != VPIPhase::StartupRestricted &&
      state->phase != VPIPhase::BeforeEndCompile) {
    setError(state, "VPI system task/function registration must occur before "
                    "elaboration");
    return nullptr;
  }
  if (registration->type != vpiSysTask && registration->type != vpiSysFunc) {
    setError(state,
             "VPI system task/function type must be vpiSysTask or vpiSysFunc");
    return nullptr;
  }
  if (registration->type == vpiSysFunc &&
      !isSystemFuncType(registration->sysfunctype)) {
    setError(state, "unsupported VPI system function return type");
    return nullptr;
  }
  if (!registration->tfname || registration->tfname[0] != '$' ||
      registration->tfname[1] == '\0') {
    setError(state, "VPI system task/function name must start with '$' and be "
                    "nonempty");
    return nullptr;
  }
  if (!isSystemTfName(registration->tfname)) {
    setError(state, "VPI system task/function name is not a simple identifier");
    return nullptr;
  }

  TALOS_RT_TRY {
    if (state->nextSystemTfId == std::numeric_limits<uint64_t>::max()) {
      setError(state, "VPI system task/function identifier space is exhausted",
               vpiSystem);
      return nullptr;
    }
    const uint64_t id = state->nextSystemTfId++;
    VPISystemTf systemTf;
    systemTf.id = id;
    systemTf.type = registration->type;
    systemTf.sysfunctype =
        registration->type == vpiSysFunc ? registration->sysfunctype : 0;
    systemTf.name = registration->tfname;
    systemTf.calltf = registration->calltf;
    systemTf.compiletf = registration->compiletf;
    systemTf.sizetf =
        registration->type == vpiSysFunc ? registration->sizetf : nullptr;
    systemTf.userData = registration->user_data;
    auto inserted = state->systemTfs.try_emplace(id, std::move(systemTf));
    if (!inserted.second) {
      setError(state, "VPI system task/function identifier collision",
               vpiInternal);
      return nullptr;
    }
    TALOS_RT_TRY { state->systemTfOrder.push_back(id); }
    TALOS_RT_CATCH_ALL {
      state->systemTfs.erase(id);
      TALOS_RT_RETHROW;
    }
    vpiHandle result = makeSystemTfHandle(state, id);
    if (!result) {
      state->systemTfs.erase(id);
      state->systemTfOrder.pop_back();
    }
    return result;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI system task/function registry is out of memory",
             vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not register VPI system task/function", vpiInternal);
    return nullptr;
  }
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_get_vlog_info(p_vpi_vlog_info info) {
  VPICallScope vpiCallScope;
  static char product[] = "talos";
  static char version[] = TALOS_VERSION_STRING;
  static char tool[] = "talos";
  static char *toolOnly[] = {tool};
  // Extension: this routine also answers in startup routines, where IEEE
  // 1800-2023 36.10.2 allows only vpi_register_systf() and vpi_register_cb(),
  // and with no VPI context at all (--vpi=off, or a thread the simulator is
  // not running). It reads no model state (H.9.5 lets even a non-context DPI
  // import call it), and cocotb and UVM's DPI code read their options this
  // way.
  VPIState *state = currentState();
  if (!info)
    return 0;
  *info = {};
  if (!state) {
    // At most argc entries, so the count fits.
    InvocationArguments *arguments = talos_rt_process_invocation_arguments();
    if (arguments) {
      info->argc = static_cast<PLI_INT32>(arguments->pointers.size());
      info->argv = arguments->pointers.data();
    } else {
      info->argc = 1;
      info->argv = toolOnly;
    }
    info->product = product;
    info->version = version;
    return 1;
  }
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(state->context->mutex);
    state->vlogArgumentScratch = state->context->vpiArguments;
    if (state->vlogArgumentScratch.empty())
      state->vlogArgumentScratch.emplace_back("talos");
    state->vlogArgumentPointers.clear();
    state->vlogArgumentPointers.reserve(state->vlogArgumentScratch.size());
    for (std::string &argument : state->vlogArgumentScratch)
      state->vlogArgumentPointers.push_back(argument.data());
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI invocation argument result is out of memory",
             vpiSystem);
    return 0;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not snapshot VPI invocation arguments", vpiInternal);
    return 0;
  }
  if (state->vlogArgumentPointers.size() > static_cast<size_t>(INT32_MAX)) {
    setError(state, "VPI invocation argument count exceeds ABI", vpiSystem);
    return 0;
  }
  info->argc = static_cast<PLI_INT32>(state->vlogArgumentPointers.size());
  info->argv = state->vlogArgumentPointers.empty()
                   ? nullptr
                   : state->vlogArgumentPointers.data();
  info->product = product;
  info->version = version;
  return 1;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_get_data(PLI_INT32, PLI_BYTE8 *,
                                                   PLI_INT32) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return 0;
  setError(state, "VPI save/restart data is unavailable", vpiNotice);
  return 0;
}

static uint64_t proceduralDelayTimeFactor(int64_t exponent) {
  if (exponent < 0 || exponent > 18)
    return 0;
  uint64_t factor = 1;
  for (; exponent != 0; --exponent)
    factor *= 10;
  return factor;
}

static std::optional<uint64_t> readProceduralDelayTicks(
    __vpiHandle &operand, const VPIExpressionInfo *expression,
    VPIExpressionPhase *phase, uint64_t scale, uint64_t quantum) {
  // IEEE 1800-2023 3.14.3. One step is expressed in global ticks.
  if (expression && expression->kind == vpiConstant &&
      expression->code == vpiOneStepConst)
    return 1;

  const auto *policy = valuePolicyFor(&operand);
  VPIValueSource source{};
  if (!policy || !valueSourceFor(&operand, *policy, source) ||
      !valueRequirementsSatisfied(&operand, source, *policy))
    return std::nullopt;
  std::vector<uint64_t> value, unknown;
  auto semanticCursor = source.semanticCursor;
  uint64_t width = source.info.bit_width;
  if (expression) {
    if (!readExpressionValue(&operand, *expression, value, unknown, phase))
      return std::nullopt;
    if (phase) {
      semanticCursor = phase->semantic;
      width = phase->width;
    }
  } else if (!readValue(&operand, source, value, unknown))
    return std::nullopt;

  talos_rt_design_semantic_type_info_v1 semantic{};
  auto *context = operand.owner->context;
  if (!width || value.empty() ||
      talos_rt_cached_design_semantic_type_info(context, semanticCursor,
                                                &semantic) != TALOS_RT_OK)
    return std::nullopt;
  // IEEE 1800-2023 9.4.1. Unknown integral delays are zero.
  if (std::any_of(unknown.begin(), unknown.end(),
                  [](uint64_t word) { return word != 0; }))
    return 0;
  uint64_t amount = value.front();
  // The simulator currently has separate out-of-range clamps for literal
  // and dynamically evaluated delays. The source expression does not record
  // which lowering path was used, so only return their common exact range.
  constexpr uint64_t maximumTicks = INT64_MAX;
  if (semantic.kind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
      semantic.kind == TALOS_RT_DESIGN_SEMANTIC_REALTIME ||
      semantic.kind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL) {
    double real = 0;
    if (semantic.kind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL && width == 32) {
      uint32_t bits = static_cast<uint32_t>(amount);
      float decoded;
      std::memcpy(&decoded, &bits, sizeof(decoded));
      real = decoded;
    } else if (width == 64) {
      std::memcpy(&real, &amount, sizeof(real));
    } else
      return std::nullopt;
    // IEEE 1800-2023 3.14.1. Round in the control's lexical timeprecision
    // before expressing the result in global precision ticks.
    double scaled = real * static_cast<double>(scale / quantum);
    double steps = std::round(scaled);
    if (real < 0 || !std::isfinite(steps) || steps >= std::ldexp(1.0, 63) ||
        steps != std::trunc(scaled + 0.5) ||
        static_cast<uint64_t>(steps) > maximumTicks / quantum)
      return std::nullopt;
    return static_cast<uint64_t>(steps) * quantum;
  }

  uint64_t packedWidth = 0;
  if (talos_rt_cached_design_semantic_bit_width(context, semanticCursor,
                                                &packedWidth) != TALOS_RT_OK ||
      packedWidth != width)
    return std::nullopt;
  bool signedValue = semantic.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED;
  bool negative = signedValue && (value[(width - 1) / 64] &
                                  (UINT64_C(1) << ((width - 1) % 64)));
  // IEEE 1800-2023 9.4.1 interprets negatives as unsigned time. This is
  // beyond the common signed scheduler bound, regardless of their width.
  if (negative || amount > maximumTicks / scale ||
      std::any_of(value.begin() + 1, value.end(),
                  [](uint64_t word) { return word != 0; }))
    return std::nullopt;
  return amount * scale;
}

static void getProceduralDelays(__vpiHandle *control, p_vpi_delay destination) {
  VPIState *state = control->owner;
  if (destination->no_of_delays != 1 || destination->pulsere_flag) {
    setError(state,
             "procedural delay controls have one delay and no pulse limits");
    return;
  }
  size_t count = destination->mtm_flag ? 3 : 1;
  std::array<s_vpi_time, 3> delays{};
  for (auto &delay : delays)
    delay.type = destination->time_type;
  if (destination->time_type == vpiSuppressTime) {
    std::copy_n(delays.begin(), count, destination->da);
    return;
  }

  // IEEE 1800-2023 37.68 and 38.10. Use the already retained expression,
  // with evaluation local to the frame from which the control was reached.
  ContextTransaction transaction(state->context);
  VPIRelationRange range{};
  bool statement = false;
  __vpiHandle operand;
  operand.owner = state;
  if (talos_rt_cached_vpi_relation_range(state->context, control->cursor,
                                         vpiDelay, false,
                                         &range) != TALOS_RT_OK ||
      range.count != 1 ||
      talos_rt_cached_vpi_relation_target(
          state->context, range.first, &operand.cursor, &operand.exactVpiType,
          &statement) != TALOS_RT_OK ||
      statement) {
    setError(state, "procedural delay expression is unavailable", vpiNotice);
    return;
  }
  inheritExpressionContext(operand, *control);
  int32_t globalPrecision = 0;
  if (!globalTimeExponent(state, globalPrecision))
    return;
  auto scope = timeScopeFor(control);
  uint64_t scale = scope ? proceduralDelayTimeFactor(int64_t(scope->timeUnit) -
                                                     globalPrecision)
                         : 0;
  uint64_t quantum = scope
                         ? proceduralDelayTimeFactor(
                               int64_t(scope->timePrecision) - globalPrecision)
                         : 0;
  if (!quantum || !scale || quantum > scale) {
    setError(state, "procedural delay timescale is unavailable", vpiNotice);
    return;
  }
  VPIExpressionInfo expression{};
  bool computed = talos_rt_cached_vpi_expression(state->context, operand.cursor,
                                                 &expression) == TALOS_RT_OK;
  for (uint32_t index = 0; index != count; ++index) {
    VPIExpressionPhase phase{index};
    auto ticks = readProceduralDelayTicks(
        operand, computed ? &expression : nullptr,
        count == 3 && computed ? &phase : nullptr, scale, quantum);
    if (!ticks) {
      if (!state->errorLevel)
        setError(state, "procedural delay value is unavailable or out of range",
                 vpiNotice);
      return;
    }
    if (destination->time_type == vpiSimTime) {
      delays[index].high = static_cast<PLI_UINT32>(*ticks >> 32);
      delays[index].low = static_cast<PLI_UINT32>(*ticks);
    } else
      delays[index].real =
          static_cast<double>(static_cast<long double>(*ticks) / scale);
    if (index == 0 && !phase.hasAlternatives) {
      std::fill_n(delays.begin() + 1, count - 1, delays.front());
      break;
    }
  }
  // Publish the array only after all requested alternatives were read.
  std::copy_n(delays.begin(), count, destination->da);
}

static void getModulePathDelays(__vpiHandle *path, p_vpi_delay destination) {
  using namespace talos::reflection;
  VPIState *state = path->owner;
  if (!talos::timing::isPathDelayCount(destination->no_of_delays)) {
    setError(state, "VPI module-path delay count must be 1, 2, 3, 6, or 12");
    return;
  }
  const size_t count = destination->no_of_delays;
  const size_t bankCount = destination->pulsere_flag ? 3 : 1;
  const size_t phaseCount = destination->mtm_flag ? 3 : 1;
  if (destination->time_type == vpiSuppressTime) {
    s_vpi_time result{};
    result.type = vpiSuppressTime;
    std::fill_n(destination->da, count * bankCount * phaseCount, result);
    return;
  }

  VPIFrozenValue value{};
  if (talos_rt_cached_vpi_frozen_value(state->context, path->cursor, &value) !=
          TALOS_RT_OK ||
      !isVPIPathTiming(value.kindAndFlags)) {
    setError(state, "VPI module-path timing is unavailable", vpiNotice);
    return;
  }
  uint32_t flags = value.kindAndFlags;
  bool hasMap = destination->mtm_flag && (flags & pathTimingCornerMap);
  uint64_t map =
      hasMap ? detail::readU64LE(value.payload + value.payloadSize - 8) : 0;

  // IEEE 1800-2023 38.10: "For path delay objects, the no_of_delays value
  // shall be 1, 2, 3, 6, or 12", whatever count describes the path; only a
  // timing check's count shall match its limits. Which transitions a count
  // reports is not stated. Talos chooses the first `count` transitions in
  // Table 30-2 order, the ones a description with that many values names, in
  // its order: a path described with that count reads back exactly, and any
  // other path reports those transitions rather than an error.
  std::array<std::array<int64_t, 12>, 12> banks;
  std::array<unsigned, 9> requested{};
  unsigned loaded = 0;
  size_t storedCount = value.bitWidth / 64;
  for (unsigned bank = 0; bank != bankCount; ++bank) {
    bool invariant =
        flags & (bank ? pathTimingPulseInvariant : pathTimingDelayInvariant);
    for (unsigned phase = 0; phase != phaseCount; ++phase) {
      unsigned index = pathTimingBankIndex(flags, bank);
      if (hasMap)
        index = pathTimingCornerIndex(map, bank, phase);
      else if (destination->mtm_flag && !invariant)
        index = pathTimingMissingCorner;
      if (index == pathTimingMissingCorner) {
        setError(state, "VPI module-path timing alternatives are unavailable",
                 vpiNotice);
        return;
      }
      requested[bank * phaseCount + phase] = index;
      if (loaded & (1u << index))
        continue;
      const uint8_t *encoded = value.payload + (storedCount * 8) * index;
      std::array<int64_t, 12> ticks{};
      for (size_t transition = 0; transition != storedCount; ++transition)
        ticks[transition] = detail::readU64LE(encoded + transition * 8);
      auto &transitions = banks[index];
      transitions = talos::timing::expandPathDelays(ticks.data(), storedCount);
      loaded |= 1u << index;
    }
  }

  uint64_t scale = 1;
  if (destination->time_type == vpiScaledRealTime) {
    int32_t precision = 0;
    if (!globalTimeExponent(state, precision))
      return;
    auto scope = timeScopeFor(path);
    scale =
        scope ? proceduralDelayTimeFactor(int64_t(scope->timeUnit) - precision)
              : 0;
    if (!scale) {
      setError(state, "VPI module-path time unit is unavailable", vpiNotice);
      return;
    }
  }
  // Table 38-2 orders the destination slots by transition, delay/reject/error
  // and then min/typ/max. Publish only after every requested bank and time
  // unit resolves.
  s_vpi_time *result = destination->da;
  for (size_t transition = 0; transition != count; ++transition)
    for (size_t slot = 0; slot != bankCount * phaseCount; ++slot) {
      uint64_t ticks = banks[requested[slot]][transition];
      s_vpi_time time{};
      time.type = destination->time_type;
      if (time.type == vpiScaledRealTime)
        time.real =
            static_cast<double>(static_cast<long double>(ticks) / scale);
      else {
        time.high = static_cast<PLI_UINT32>(ticks >> 32);
        time.low = static_cast<PLI_UINT32>(ticks);
      }
      *result++ = time;
    }
}

static int64_t frozenDelay(const VPIFrozenValue &value, unsigned bank,
                           size_t count, unsigned slot, bool primitive) {
  auto read = [&](unsigned position) {
    return static_cast<int64_t>(talos::reflection::detail::readU64LE(
        value.payload + (bank * count + position) * 8));
  };
  if (primitive && count == 1)
    return read(0);
  if (primitive && count == 2 && slot == 2)
    return std::min(read(0), read(1));
  return read(slot);
}

static VPITimingLimitBanks originalTimingLimits(const VPIFrozenValue &value,
                                                size_t count) {
  using namespace talos::reflection;
  unsigned distinctBank =
      (value.kindAndFlags & timingCheckActiveMask) >> timingCheckActiveShift;
  unsigned writePhase = (value.kindAndFlags & timingCheckWritePhaseMask) >>
                        timingCheckWritePhaseShift;
  VPITimingLimitBanks limits;
  limits.active = writePhase     ? writePhase - 1
                  : distinctBank ? distinctBank - 1
                                 : 0;
  limits.available =
      distinctBank || (value.kindAndFlags & timingCheckLimitsInvariant)
          ? 7
          : 1u << limits.active;
  bool primitive = isVPIPrimitiveTiming(value.kindAndFlags);
  for (unsigned phase = 0; phase != 3; ++phase)
    if (limits.available & (1u << phase))
      for (size_t slot = 0; slot != (primitive ? 3 : count); ++slot)
        limits.ticks[phase][slot] = frozenDelay(value, distinctBank ? phase : 0,
                                                count, slot, primitive);
  return limits;
}

static bool timingLimitOverride(VPIState *state, uint64_t identity,
                                VPITimingLimitBanks &limits) {
  if (!state)
    return false;
  std::lock_guard<std::mutex> lock(state->timingLimitsMutex);
  auto found = state->timingLimitOverrides.find(identity);
  if (found == state->timingLimitOverrides.end())
    return false;
  limits = found->second;
  return true;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_bind_delay_cells(
    talos_rt_context *context, const uint64_t *cellBits, uint64_t cellCount,
    const uint64_t *owners, uint64_t ownerCount) {
  if (!context || !context->execution || (cellCount && !cellBits) ||
      (ownerCount && !owners) ||
      ownerCount > UINT64_MAX / TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS)
    return TALOS_RT_INVALID_ARGUMENT;
  // Reject cells that leave the state or share a bit, and a table whose
  // records are unordered, overlap, or leave the cells, so vpi_put_delays
  // can trust a binary search and the cell range it finds.
  std::vector<uint64_t> words;
  std::vector<std::pair<uint64_t, uint64_t>> ranges;
  TALOS_RT_TRY {
    words.assign(cellBits, cellBits + cellCount);
    ranges.reserve(ownerCount);
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_MEMORY; }
  uint64_t stateBits = context->execution->state_bit_count;
  std::sort(words.begin(), words.end());
  for (size_t index = 0; index != words.size(); ++index)
    if (words[index] > stateBits || stateBits - words[index] < 64 ||
        (index && words[index] - words[index - 1] < 64))
      return TALOS_RT_INVALID_ARGUMENT;
  for (uint64_t index = 0; index != ownerCount; ++index) {
    const uint64_t *owner = owners + index * TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS;
    if ((owner[0] != TALOS_RT_VPI_DELAY_CELL_TIMING_CHECK &&
         owner[0] != TALOS_RT_VPI_DELAY_CELL_PRIMITIVE) ||
        owner[3] == 0 || owner[2] > cellCount ||
        owner[3] > cellCount - owner[2])
      return TALOS_RT_INVALID_ARGUMENT;
    if (index != 0) {
      const uint64_t *previous = owner - TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS;
      if (std::make_pair(previous[0], previous[1]) >=
          std::make_pair(owner[0], owner[1]))
        return TALOS_RT_INVALID_ARGUMENT;
    }
    ranges.emplace_back(owner[2], owner[3]);
  }
  std::sort(ranges.begin(), ranges.end());
  for (size_t index = 1; index < ranges.size(); ++index)
    if (ranges[index - 1].first + ranges[index - 1].second >
        ranges[index].first)
      return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  context->vpiDelayCellBits = cellBits;
  context->vpiDelayCellCount = cellCount;
  context->vpiDelayCellOwners = owners;
  context->vpiDelayCellOwnerCount = ownerCount;
  return TALOS_RT_OK;
}

// The delay cells the generated code reads for one writable object, as
// {first cell, cell count}.
static std::optional<std::pair<uint64_t, uint64_t>>
boundDelayCells(const talos_rt_context *context, uint64_t kind,
                uint64_t identity) {
  const uint64_t *begin = context->vpiDelayCellOwners;
  uint64_t low = 0, high = context->vpiDelayCellOwnerCount;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    const uint64_t *owner = begin + middle * TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS;
    if (std::make_pair(owner[0], owner[1]) < std::make_pair(kind, identity))
      low = middle + 1;
    else
      high = middle;
  }
  if (low == context->vpiDelayCellOwnerCount)
    return std::nullopt;
  const uint64_t *owner = begin + low * TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS;
  if (owner[0] != kind || owner[1] != identity)
    return std::nullopt;
  return std::make_pair(owner[2], owner[3]);
}

static void getBankedDelays(__vpiHandle *check, p_vpi_delay destination,
                            bool primitive) {
  using namespace talos::reflection;
  VPIState *state = check->owner;
  if (destination->pulsere_flag) {
    setError(state, "VPI delay object has no pulse limits");
    return;
  }
  auto flags =
      talos_rt_cached_vpi_timing_check_flags(state->context, check->cursor);
  const int count = destination->no_of_delays;
  if (primitive ? (count != 2 && count != 3)
                : (!flags || count != int(vpiTimingCheckLimitCount(*flags)))) {
    setError(state, primitive
                        ? "VPI primitives need two or three delays"
                        : "VPI timing-check delay count must match its limits");
    return;
  }
  const size_t limitCount = count;
  const unsigned phases = destination->mtm_flag ? 3 : 1;
  if (destination->time_type == vpiSuppressTime) {
    s_vpi_time time{};
    time.type = vpiSuppressTime;
    std::fill_n(destination->da, limitCount * phases, time);
    return;
  }
  VPIFrozenValue value{};
  if (talos_rt_cached_vpi_frozen_value(state->context, check->cursor, &value) !=
          TALOS_RT_OK ||
      !(primitive ? isVPIPrimitiveTiming(value.kindAndFlags)
                  : isVPITimingCheckLimits(value.kindAndFlags))) {
    setError(state, "VPI delay metadata is unavailable", vpiNotice);
    return;
  }
  VPITimingLimitBanks changed;
  bool overridden = false;
  if (value.kindAndFlags & timingCheckWritePhaseMask) {
    if (primitive) {
      if (auto actor = talos_rt_cached_vpi_primitive_delay_actor(
              state->context, check->cursor)) {
        std::lock_guard<std::mutex> lock(state->timingLimitsMutex);
        auto found = state->primitiveDelayOverrides.find(*actor);
        if (found != state->primitiveDelayOverrides.end()) {
          changed = found->second;
          overridden = true;
        }
      }
    } else {
      talos_rt_design_info_v1 info{};
      if (!infoFor(check, info))
        return;
      overridden = timingLimitOverride(state, info.handle.id, changed);
    }
  }
  unsigned distinctBank =
      (value.kindAndFlags & timingCheckActiveMask) >> timingCheckActiveShift;
  bool alternatives =
      overridden
          ? changed.available == 7
          : distinctBank || (value.kindAndFlags & timingCheckLimitsInvariant);
  if (destination->mtm_flag && !alternatives) {
    setError(state, "VPI delay alternatives are unavailable", vpiNotice);
    return;
  }
  uint64_t scale = 1;
  if (destination->time_type == vpiScaledRealTime) {
    int32_t precision = 0;
    if (!globalTimeExponent(state, precision))
      return;
    auto scope = timeScopeFor(check);
    scale =
        scope ? proceduralDelayTimeFactor(int64_t(scope->timeUnit) - precision)
              : 0;
    if (!scale) {
      setError(state, "VPI delay time unit is unavailable", vpiNotice);
      return;
    }
  }
  for (size_t limit = 0; limit != limitCount; ++limit)
    for (unsigned phase = 0; phase != phases; ++phase) {
      unsigned bank =
          distinctBank ? (phases == 3 ? phase : distinctBank - 1) : 0;
      int64_t ticks =
          overridden
              ? changed.ticks[phases == 3 ? phase : changed.active][limit]
              : frozenDelay(value, bank, value.bitWidth / 64, limit, primitive);
      uint64_t bits = static_cast<uint64_t>(ticks);
      s_vpi_time time{};
      time.type = destination->time_type;
      if (time.type == vpiScaledRealTime)
        time.real =
            static_cast<double>(static_cast<long double>(ticks) / scale);
      else {
        time.high = static_cast<PLI_UINT32>(bits >> 32);
        time.low = static_cast<PLI_UINT32>(bits);
      }
      destination->da[limit * phases + phase] = time;
    }
}

extern "C" TALOS_VPI_EXPORT void vpi_put_delays(vpiHandle opaque,
                                                p_vpi_delay source) {
  using namespace talos::reflection;
  VPICallScope vpiCallScope;
  if (rejectCompiletfMutation(
          currentState(),
          "vpi_put_delays is not available while compiletf runs, before "
          "cbEndOfCompile"))
    return;
  __vpiHandle *check = validate(opaque);
  if (!check || !allowProtectedSource(check, "vpi_put_delays"))
    return;
  auto *state = check->owner;
  auto *context = state->context;
  if (!context->execution ||
      !(context->execution->flags & TALOS_RT_EXECUTION_VPI_WRITE)) {
    setError(state, "VPI mutation requires --vpi=full");
    return;
  }
  if (state->activeTimeReason == cbReadOnlySynch) {
    setError(state, "VPI writes are forbidden in the Postponed region");
    return;
  }
  const int type = vpiTypeForHandle(check);
  const bool primitive = type == vpiGate;
  // Module-path delay changes use the cells owned by run-time SDF annotation.
  if ((!primitive && type != vpiTchk) || check->form != VPIObjectForm::Design) {
    setError(state, "VPI delay writes are unavailable for this object");
    return;
  }
  if (!source || !source->da ||
      (source->time_type != vpiSimTime &&
       source->time_type != vpiScaledRealTime)) {
    setError(state, "VPI delay writes require a numeric delay array");
    return;
  }
  auto flags = talos_rt_cached_vpi_timing_check_flags(context, check->cursor);
  int supplied = source->no_of_delays;
  if (source->pulsere_flag ||
      (primitive
           ? supplied != 2 && supplied != 3
           : (!flags || supplied != int(vpiTimingCheckLimitCount(*flags))))) {
    setError(
        state,
        "VPI delay write must supply the declared limits without pulse fields");
    return;
  }
  unsigned count = supplied;

  VPIFrozenValue frozen{};
  if (talos_rt_cached_vpi_frozen_value(context, check->cursor, &frozen) !=
          TALOS_RT_OK ||
      !(primitive ? isVPIPrimitiveTiming(frozen.kindAndFlags)
                  : isVPITimingCheckLimits(frozen.kindAndFlags)) ||
      !(frozen.kindAndFlags & timingCheckWritePhaseMask)) {
    setError(state, "VPI delay writes are unavailable for this object",
             vpiNotice);
    return;
  }
  if (source->mtm_flag && !(frozen.kindAndFlags & timingCheckWriteAllCorners)) {
    setError(state, "VPI cannot replace this object's alternate delays",
             vpiNotice);
    return;
  }
  uint64_t identity;
  if (primitive) {
    auto actor =
        talos_rt_cached_vpi_primitive_delay_actor(context, check->cursor);
    if (!actor)
      return;
    identity = *actor;
  } else {
    talos_rt_design_info_v1 info{};
    if (!infoFor(check, info))
      return;
    identity = info.handle.id;
  }
  uint64_t unit = 1, quantum = 1;
  if (source->time_type == vpiScaledRealTime) {
    int32_t precision = 0;
    if (!globalTimeExponent(state, precision))
      return;
    auto scope = timeScopeFor(check);
    unit = scope
               ? proceduralDelayTimeFactor(int64_t(scope->timeUnit) - precision)
               : 0;
    quantum = scope ? proceduralDelayTimeFactor(int64_t(scope->timePrecision) -
                                                precision)
                    : 0;
    if (!quantum || !unit || unit % quantum) {
      setError(state, "VPI timing-check time unit is unavailable", vpiNotice);
      return;
    }
  }
  std::array<std::array<int64_t, 3>, 3> input{};
  unsigned phases = source->mtm_flag ? 3 : 1;
  for (unsigned phase = 0; phase != phases; ++phase)
    for (unsigned slot = 0; slot != count; ++slot) {
      const s_vpi_time &time = source->da[slot * phases + phase];
      if (source->time_type == vpiSimTime) {
        uint64_t bits = (uint64_t{time.high} << 32) | time.low;
        input[phase][slot] = static_cast<int64_t>(bits);
      } else {
        long double rounded =
            std::round(static_cast<long double>(time.real) * (unit / quantum)) *
            quantum;
        if (!std::isfinite(rounded) || rounded < -0x1p63L ||
            rounded >= 0x1p63L) {
          setError(state, "VPI timing-check limit is out of range");
          return;
        }
        input[phase][slot] = static_cast<int64_t>(rounded);
      }
    }

  // Decode and validate the complete replacement before publishing any
  // field. A selected-only write preserves the other known alternatives.
  const char *error = nullptr;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    auto cells = boundDelayCells(
        context,
        primitive ? TALOS_RT_VPI_DELAY_CELL_PRIMITIVE
                  : TALOS_RT_VPI_DELAY_CELL_TIMING_CHECK,
        identity);
    // A gate without a delay specification has no cells: the runtime keeps
    // the delays VPI gives it (VPIGateDelays.cpp).
    bool gate = !cells && primitive && context->vpiGateSites;
    if (!gate && (!cells || cells->second != (primitive ? 3 : count))) {
      setError(state, "VPI-writable object has no executable delay cells",
               vpiInternal);
      return;
    }
    std::lock_guard<std::mutex> lock(state->timingLimitsMutex);
    auto &overrides = primitive ? state->primitiveDelayOverrides
                                : state->timingLimitOverrides;
    auto found = overrides.find(identity);
    const bool overridden = found != overrides.end();
    auto next = overridden ? found->second
                           : originalTimingLimits(frozen, frozen.bitWidth / 64);
    for (unsigned phase = 0; phase != phases && !error; ++phase) {
      unsigned bank = phases == 3 ? phase : next.active;
      if (source->append_flag && !(next.available & (1u << bank))) {
        error = "VPI cannot append to an unknown timing limit";
        break;
      }
      for (unsigned slot = 0; slot != count; ++slot) {
        __int128 ticks = input[phase][slot];
        if (source->append_flag)
          ticks += next.ticks[bank][slot];
        if (ticks < 0 || ticks > INT64_MAX) {
          error = "VPI timing-check write requires limits within the "
                  "nonnegative tick range";
          break;
        }
        next.ticks[bank][slot] = static_cast<int64_t>(ticks);
      }
      if (primitive && count == 2)
        next.ticks[bank][2] =
            std::min(next.ticks[bank][0], next.ticks[bank][1]);
      next.available |= 1u << bank;
    }
    // Allocate the reflected banks before changing any executable state, and
    // publish them only once that change succeeds, so that a failed write
    // leaves both as they were: vpi_get_delays reads the old banks, and a
    // retried append adds its delta once.
    std::remove_reference_t<decltype(overrides)> staged;
    if (!error && !overridden) {
      overrides.reserve(overrides.size() + 1);
      staged.emplace(identity, next);
    }
    if (!error && gate) {
      ContextMutexLock contextLock(context);
      const auto &ticks = next.ticks[next.active];
      talos_rt_status status = talos_rt_vpi_gate_set_delays_unlocked(
          context, identity,
          {static_cast<uint64_t>(ticks[0]), static_cast<uint64_t>(ticks[1]),
           static_cast<uint64_t>(ticks[2])});
      if (status == TALOS_RT_INVALID_ARGUMENT) {
        error = "VPI-writable object has no executable delay cells";
      } else if (status != TALOS_RT_OK) {
        context->schedulerStatus = status;
        error = "VPI could not move the gate's processes to bytecode";
      }
    }
    if (!error) {
      // Neither store allocates: the node exists, and the reservation
      // leaves room for it.
      if (overridden)
        found->second = next;
      else
        overrides.insert(staged.extract(staged.begin()));
      // IEEE 1800-2023 38.32 sets an object's delays but does not address
      // transitions already scheduled with the old ones. Talos (an
      // implementation choice) schedules the primitive's next output change
      // with the new active bank, choosing among rise, fall and turn-off as
      // 28.16 describes, and a transition already scheduled keeps the delay
      // it was scheduled with. A timing check compares its next event with
      // the new limits. The context transaction serializes these stores with
      // every evaluation, so no code reads a partly published bank.
      for (uint64_t slot = 0; cells && slot != cells->second; ++slot) {
        [[maybe_unused]] auto status = talos_rt_write_delay_cell(
            context, context->vpiDelayCellBits[cells->first + slot],
            static_cast<uint64_t>(next.ticks[next.active][slot]));
        assert(status == TALOS_RT_OK && "delay cell range validated at bind");
      }
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI timing-check override", vpiSystem);
    return;
  }
  if (error)
    setError(state, error);
}

extern "C" TALOS_VPI_EXPORT void vpi_get_delays(vpiHandle opaque,
                                                p_vpi_delay destination) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return;
  if (!destination) {
    setError(state, "VPI delay destination is null");
    return;
  }
  __vpiHandle *handle = findHandle(opaque);
  if (!handle)
    return;
  const bool interModPath = handle->kind == VPIHandleKind::InterModPath;
  const bool procedural =
      handle->statement && vpiTypeForHandle(handle) == vpiDelayControl;
  const bool modulePath = handle->kind == VPIHandleKind::Object &&
                          !handle->statement &&
                          vpiTypeForHandle(handle) == vpiModPath;
  const bool timingCheck = handle->kind == VPIHandleKind::Object &&
                           !handle->statement &&
                           vpiTypeForHandle(handle) == vpiTchk;
  const bool primitive = handle->kind == VPIHandleKind::Object &&
                         !handle->statement &&
                         vpiTypeForHandle(handle) == vpiGate;
  if (!interModPath && !allowProtectedSource(handle, "vpi_get_delays"))
    return;
  if (!interModPath && handle->kind != VPIHandleKind::Object) {
    setError(state, "VPI handle does not have delay metadata", vpiNotice);
    return;
  }
  talos_rt_design_info_v1 info{};
  if (!interModPath && !procedural && !modulePath && !timingCheck &&
      !primitive) {
    if (!infoFor(handle, info))
      return;
    if (info.kind != TALOS_RT_DESIGN_RECORD_NET) {
      setError(state, "VPI delay metadata is unavailable", vpiNotice);
      return;
    }
  }
  const PLI_INT32 minimumDelayCount = interModPath ? 2 : 1;
  if (!procedural && !modulePath && !timingCheck && !primitive &&
      (destination->no_of_delays < minimumDelayCount ||
       destination->no_of_delays > 3)) {
    setError(state,
             interModPath
                 ? "VPI intermodule-path delay count must be two or three"
                 : "VPI net delay count must be between one and three");
    return;
  }
  switch (destination->time_type) {
  case vpiScaledRealTime:
  case vpiSimTime:
  case vpiSuppressTime:
    break;
  default:
    setError(state, "unsupported VPI delay time format");
    return;
  }
  if (!destination->da) {
    setError(state, "VPI delay value array is null");
    return;
  }
  if (procedural) {
    getProceduralDelays(handle, destination);
    return;
  }
  if (modulePath) {
    getModulePathDelays(handle, destination);
    return;
  }
  if (timingCheck || primitive) {
    getBankedDelays(handle, destination, primitive);
    return;
  }

  VPINetDelayValue delay{};
  if (!interModPath) {
    uint64_t bitOffset =
        handle->form == VPIObjectForm::Indexed ? handle->selectionBitOffset : 0;
    talos_rt_status status =
        talos_rt_cached_vpi_net_delay(handle->owner->context, handle->cursor,
                                      bitOffset, info.bit_width, &delay);
    if (status != TALOS_RT_OK) {
      setError(state,
               status == TALOS_RT_EOF ? "VPI delay metadata is unavailable"
                                      : "VPI net delay image lookup failed",
               status == TALOS_RT_EOF ? vpiNotice : vpiInternal);
      return;
    }
  }

  int32_t precision = 0;
  int32_t unit = 0;
  long double timeScale = 1.0L;
  if (destination->time_type == vpiScaledRealTime) {
    if (!globalTimeExponent(state, precision))
      return;
    __vpiHandle pathPort;
    __vpiHandle *timeObject = handle;
    if (interModPath) {
      if (handle->interModPathEndpoints.size() < 2) {
        setError(state, "VPI intermodule-path endpoints are invalid",
                 vpiInternal);
        return;
      }
      pathPort.owner = state;
      pathPort.cursor = handle->interModPathEndpoints.back().cursor;
      pathPort.exactVpiType = handle->interModPathEndpoints.back().exactVpiType;
      timeObject = &pathPort;
    }
    auto scope = timeScopeFor(timeObject);
    if (!scope) {
      setError(state, "VPI object timescale metadata is unavailable",
               vpiNotice);
      return;
    }
    unit = scope->timeUnit;
    timeScale = std::pow(10.0L, static_cast<long double>(precision - unit));
  }
  const std::array<int64_t, 3> values{delay.rise, delay.fall, delay.third};
  const size_t mtmCount = destination->mtm_flag ? 3 : 1;
  const size_t pulseCount = destination->pulsere_flag ? 3 : 1;
  for (size_t delayIndex = 0;
       delayIndex != static_cast<size_t>(destination->no_of_delays);
       ++delayIndex) {
    for (size_t pulseIndex = 0; pulseIndex != pulseCount; ++pulseIndex) {
      for (size_t mtmIndex = 0; mtmIndex != mtmCount; ++mtmIndex) {
        const size_t resultIndex = delayIndex * pulseCount * mtmCount +
                                   pulseIndex * mtmCount + mtmIndex;
        s_vpi_time &result = destination->da[resultIndex];
        result = {};
        result.type = destination->time_type;
        int64_t ticks = values[delayIndex];
        switch (destination->time_type) {
        case vpiSimTime: {
          uint64_t encoded = static_cast<uint64_t>(ticks);
          result.high = static_cast<PLI_UINT32>(encoded >> 32);
          result.low = static_cast<PLI_UINT32>(encoded);
          break;
        }
        case vpiScaledRealTime:
          result.real = ticks == -1
                            ? -1.0
                            : static_cast<double>(
                                  static_cast<long double>(ticks) * timeScale);
          break;
        case vpiSuppressTime:
          break;
        }
      }
    }
  }
}

struct VPIArrayDimension {
  int64_t left = 0;
  int64_t right = 0;
  uint64_t extent = 0;
};

bool checkedArrayProduct(size_t left, size_t right, size_t &result) {
  if (right != 0 && left > std::numeric_limits<size_t>::max() / right)
    return false;
  result = left * right;
  return true;
}

uint64_t signExtendArrayElement(uint64_t value, uint64_t width) {
  if (width == 0 || width >= 64 || (value & (uint64_t{1} << (width - 1))) == 0)
    return value;
  return value | (~uint64_t{0} << width);
}

bool prepareArrayElement(__vpiHandle *source,
                         talos::reflection::VPIIndexedAccessKind accessKind,
                         uint32_t rootType,
                         const std::vector<VPISelectionStep> &baseSteps,
                         const std::vector<VPIArrayDimension> &dimensions,
                         uint64_t flattened, __vpiHandle &element,
                         talos_rt_design_info_v1 &info) {
  std::vector<int64_t> coordinates(dimensions.size());
  for (size_t dimension = dimensions.size(); dimension != 0;) {
    --dimension;
    const VPIArrayDimension &range = dimensions[dimension];
    const uint64_t ordinal = flattened % range.extent;
    flattened /= range.extent;
    coordinates[dimension] = range.left >= range.right
                                 ? range.left - static_cast<int64_t>(ordinal)
                                 : range.left + static_cast<int64_t>(ordinal);
  }
  if (flattened != 0)
    return false;
  std::vector<VPISelectionStep> selected = baseSteps;
  selected.reserve(baseSteps.size() + coordinates.size());
  for (int64_t index : coordinates)
    if (!appendIndexedSelection(source, accessKind, index, selected))
      return false;
  if (selected.empty() || !indexedInfoForSteps(source, selected, info))
    return false;

  element.owner = source->owner;
  element.kind = VPIHandleKind::Object;
  element.form = VPIObjectForm::Indexed;
  element.cursor = source->cursor;
  element.semanticCursor = selected.back().semanticType;
  element.exactVpiType = selected.back().exactVpiType;
  element.statement = source->statement;
  element.classDefinitionOrigin = source->classDefinitionOrigin;
  element.dynamicObject = source->dynamicObject;
  element.dynamicIdentity = source->dynamicIdentity;
  element.frameActivation = source->frameActivation;
  element.localDeclarationID = source->localDeclarationID;
  element.suppressSemanticDimension = selected.back().suppressSemanticDimension;
  element.selectionRootType = rootType;
  element.selectionAccessKind = accessKind;
  element.selectionBitOffset = selected.back().bitOffset;
  element.selectionSteps = std::move(selected);
  element.hasInfo = true;
  element.info = info;
  return true;
}

void *arrayValueCallerBuffer(p_vpi_arrayvalue value) {
  switch (value->format) {
  case vpiIntVal:
    return value->value.integers;
  case vpiShortIntVal:
    return value->value.shortints;
  case vpiLongIntVal:
    return value->value.longints;
  case vpiRawTwoStateVal:
  case vpiRawFourStateVal:
    return value->value.rawvals;
  case vpiVectorVal:
    return value->value.vectors;
  case vpiTimeVal:
    return value->value.times;
  case vpiRealVal:
    return value->value.reals;
  case vpiShortRealVal:
    return value->value.shortreals;
  default:
    return nullptr;
  }
}

void clearArrayValuePointer(p_vpi_arrayvalue value) {
  switch (value->format) {
  case vpiIntVal:
    value->value.integers = nullptr;
    return;
  case vpiShortIntVal:
    value->value.shortints = nullptr;
    return;
  case vpiLongIntVal:
    value->value.longints = nullptr;
    return;
  case vpiVectorVal:
    value->value.vectors = nullptr;
    return;
  case vpiTimeVal:
    value->value.times = nullptr;
    return;
  case vpiRealVal:
    value->value.reals = nullptr;
    return;
  case vpiShortRealVal:
    value->value.shortreals = nullptr;
    return;
  case vpiRawTwoStateVal:
  case vpiRawFourStateVal:
  default:
    value->value.rawvals = nullptr;
    return;
  }
}

void failArrayValueQuery(VPIState *state, p_vpi_arrayvalue destination,
                         const char *message, int level = vpiError) {
  if (destination)
    clearArrayValuePointer(destination);
  setError(state, message, level);
}

struct VPIArraySection {
  __vpiHandle first;
  talos_rt_design_info_v1 info{};
  uint64_t stride = 0;
};

// Both array routines use the declared left-to-right order, advancing the
// rightmost unpacked index first (lrm-2023.txt:73853–73863).
static bool resolveVPIArraySection(__vpiHandle *source,
                                   const PLI_INT32 *indices, PLI_UINT32 num,
                                   VPIArraySection &section,
                                   PLI_INT32 argumentError) {
  VPIState *state = source->owner;
  if (source->kind != VPIHandleKind::Object || source->classDefinitionOrigin ||
      (source->form != VPIObjectForm::Design &&
       source->form != VPIObjectForm::Indexed)) {
    setError(state, "VPI array query requires static design storage");
    return false;
  }
  const uint32_t sourceType = static_cast<uint32_t>(vpiTypeForHandle(source));
  if (sourceType != vpiRegArray && sourceType != vpiNetArray &&
      sourceType != vpiInterconnectArray) {
    setError(state, "VPI array query requires an unpacked array object",
             argumentError);
    return false;
  }
  if (num == 0 || !indices) {
    setError(state, "VPI array query requires a start index and values");
    return false;
  }
  const auto *access = talos::reflection::findVPIIndexedAccess(sourceType);
  const auto accessKind =
      source->form == VPIObjectForm::Indexed ? source->selectionAccessKind
      : access                               ? access->accessKind
               : talos::reflection::VPIIndexedAccessKind::RelationElement;
  if (!access ||
      accessKind == talos::reflection::VPIIndexedAccessKind::RelationElement) {
    setError(state, "VPI array query has no fixed storage geometry",
             argumentError);
    return false;
  }
  const uint32_t rootType = source->form == VPIObjectForm::Indexed
                                ? source->selectionRootType
                                : sourceType;
  std::vector<VPISelectionStep> baseSteps;
  std::vector<VPIArrayDimension> dimensions;
  TALOS_RT_TRY {
    if (source->form == VPIObjectForm::Indexed)
      baseSteps = source->selectionSteps;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI array selection", vpiSystem);
    return false;
  }

  talos_rt_design_info_v1 object{};
  if (!infoFor(source, object) || object.type_offset == 0) {
    setError(state, "VPI array storage metadata is unavailable", vpiInternal);
    return false;
  }
  talos_rt_design_cursor_v1 physical{
      baseSteps.empty() ? object.type_offset
                        : baseSteps.back().physicalType.offset};
  talos_rt_design_type_info_v1 elementType{};
  uint64_t elementCount = 1;
  TALOS_RT_TRY {
    for (;;) {
      if (talos_rt_cached_design_type_info(state->context, physical,
                                           &elementType) != TALOS_RT_OK) {
        setError(state, "VPI array type metadata is invalid", vpiInternal);
        return false;
      }
      if (elementType.kind != TALOS_RT_DESIGN_TYPE_ARRAY ||
          (elementType.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0)
        break;
      uint64_t ignored = 0, extent = 0;
      if (!sourceIndexOrdinal(elementType.range_left, elementType.range_right,
                              elementType.range_left, ignored, extent) ||
          extent == 0 || elementCount > UINT64_MAX / extent) {
        setError(state, "VPI array range metadata is invalid", vpiInternal);
        return false;
      }
      dimensions.push_back(
          {elementType.range_left, elementType.range_right, extent});
      section.stride = elementType.bit_width / extent;
      elementCount *= extent;
      physical = elementType.element_type;
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI array geometry", vpiSystem);
    return false;
  }
  if (dimensions.empty() || elementType.bit_width == 0 ||
      ((elementType.kind == TALOS_RT_DESIGN_TYPE_STRUCT ||
        elementType.kind == TALOS_RT_DESIGN_TYPE_UNION) &&
       (elementType.flags & TALOS_RT_DESIGN_TYPE_PACKED) == 0)) {
    setError(state, "VPI array element is not a packed static value",
             argumentError);
    return false;
  }

  uint64_t first = 0;
  for (size_t dimension = 0; dimension != dimensions.size(); ++dimension) {
    uint64_t ordinal = 0, extent = 0;
    const VPIArrayDimension &range = dimensions[dimension];
    if (!sourceIndexOrdinal(range.left, range.right, indices[dimension],
                            ordinal, extent) ||
        first > (UINT64_MAX - ordinal) / extent) {
      setError(state, "VPI array start index is out of range", argumentError);
      return false;
    }
    first = first * extent + ordinal;
  }
  if (first >= elementCount ||
      static_cast<uint64_t>(num) > elementCount - first) {
    setError(state, "VPI array section exceeds the declared range",
             argumentError);
    return false;
  }

  TALOS_RT_TRY {
    if (!prepareArrayElement(source, accessKind, rootType, baseSteps,
                             dimensions, first, section.first, section.info)) {
      setError(state, "VPI array element metadata is unavailable", vpiInternal);
      return false;
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI array element", vpiSystem);
    return false;
  }
  return true;
}

static bool arrayValueGroups(PLI_UINT32 format, uint64_t width,
                             size_t &groups) {
  groups = 1;
  if (format == vpiVectorVal)
    return checkedWordCount(width, 32, groups);
  if (format != vpiRawTwoStateVal && format != vpiRawFourStateVal)
    return true;
  if (!checkedWordCount(width, 8, groups))
    return false;
  if (format == vpiRawTwoStateVal)
    return true;
  return checkedArrayProduct(groups, 2, groups);
}

extern "C" TALOS_VPI_EXPORT void
vpi_get_value_array(vpiHandle opaque, p_vpi_arrayvalue destination,
                    PLI_INT32 *indices, PLI_UINT32 num) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return;
  if (!destination) {
    setError(state, "VPI array-value destination is null");
    return;
  }
  void *const callerBuffer = arrayValueCallerBuffer(destination);
  clearArrayValuePointer(destination);
  __vpiHandle *source = findHandle(opaque);
  if (!source)
    return;
  if (!allowProtectedSource(source, "vpi_get_value_array") ||
      rejectUnavailableVariableValue(source))
    return;
  if ((destination->flags & ~vpiUserAllocFlag) != 0) {
    failArrayValueQuery(state, destination,
                        "VPI array query has invalid allocation flags");
    return;
  }
  const bool userAllocated = (destination->flags & vpiUserAllocFlag) != 0;

  VPIArraySection section;
  if (!resolveVPIArraySection(source, indices, num, section, vpiNotice))
    return;
  auto &firstElement = section.first;
  const auto &firstInfo = section.info;
  const uint64_t elementStride = section.stride;
  const uint32_t elementVPIType = firstElement.exactVpiType;
  if (!talos::reflection::acceptsVPIArrayValueFormat(destination->format,
                                                     elementVPIType)) {
    failArrayValueQuery(
        state, destination,
        "VPI array value format does not match its element type", vpiNotice);
    return;
  }
  if (userAllocated && !callerBuffer) {
    failArrayValueQuery(state, destination,
                        "VPI array query user buffer is null");
    return;
  }
  const bool signedElement = valueSigned(&firstElement, firstInfo);

  size_t groups = 0;
  size_t outputCount = 0;
  if (!arrayValueGroups(destination->format, firstInfo.bit_width, groups) ||
      !checkedArrayProduct(groups, static_cast<size_t>(num), outputCount)) {
    failArrayValueQuery(state, destination,
                        "VPI array result exceeds host capacity", vpiSystem);
    return;
  }

  TALOS_RT_TRY {
    switch (destination->format) {
    case vpiIntVal:
      if (!userAllocated) {
        state->arrayIntegerScratch.resize(outputCount);
        destination->value.integers = state->arrayIntegerScratch.data();
      } else
        destination->value.integers = static_cast<PLI_INT32 *>(callerBuffer);
      break;
    case vpiShortIntVal:
      if (!userAllocated) {
        state->arrayShortIntScratch.resize(outputCount);
        destination->value.shortints = state->arrayShortIntScratch.data();
      } else
        destination->value.shortints = static_cast<PLI_INT16 *>(callerBuffer);
      break;
    case vpiLongIntVal:
      if (!userAllocated) {
        state->arrayLongIntScratch.resize(outputCount);
        destination->value.longints = state->arrayLongIntScratch.data();
      } else
        destination->value.longints = static_cast<PLI_INT64 *>(callerBuffer);
      break;
    case vpiRawTwoStateVal:
    case vpiRawFourStateVal:
      if (!userAllocated) {
        state->arrayRawScratch.resize(outputCount);
        destination->value.rawvals = state->arrayRawScratch.data();
      } else
        destination->value.rawvals = static_cast<PLI_BYTE8 *>(callerBuffer);
      break;
    case vpiVectorVal:
      if (!userAllocated) {
        state->arrayVectorScratch.resize(outputCount);
        destination->value.vectors = state->arrayVectorScratch.data();
      } else
        destination->value.vectors = static_cast<s_vpi_vecval *>(callerBuffer);
      break;
    case vpiTimeVal:
      if (!userAllocated) {
        state->arrayTimeScratch.resize(outputCount);
        destination->value.times = state->arrayTimeScratch.data();
      } else
        destination->value.times = static_cast<s_vpi_time *>(callerBuffer);
      break;
    case vpiRealVal:
      if (!userAllocated) {
        state->arrayRealScratch.resize(outputCount);
        destination->value.reals = state->arrayRealScratch.data();
      } else
        destination->value.reals = static_cast<double *>(callerBuffer);
      break;
    case vpiShortRealVal:
      if (!userAllocated) {
        state->arrayShortRealScratch.resize(outputCount);
        destination->value.shortreals = state->arrayShortRealScratch.data();
      } else
        destination->value.shortreals = static_cast<float *>(callerBuffer);
      break;
    default:
      failArrayValueQuery(state, destination,
                          "unsupported VPI array value format", vpiNotice);
      return;
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    failArrayValueQuery(state, destination, "VPI array result is out of memory",
                        vpiSystem);
    return;
  }
  TALOS_RT_CATCH_ALL {
    failArrayValueQuery(state, destination,
                        "could not allocate VPI array result", vpiInternal);
    return;
  }

  if (!elementStride || firstInfo.bit_width > elementStride ||
      static_cast<uint64_t>(num - 1) >
          (UINT64_MAX - firstInfo.bit_width) / elementStride) {
    failArrayValueQuery(state, destination, "VPI array read width overflows",
                        vpiSystem);
    return;
  }
  const uint64_t readWidth =
      elementStride * static_cast<uint64_t>(num - 1) + firstInfo.bit_width;
  if (firstElement.selectionBitOffset >
      UINT64_MAX - elementStride * static_cast<uint64_t>(num - 1)) {
    failArrayValueQuery(state, destination, "VPI array read offset overflows",
                        vpiSystem);
    return;
  }
  size_t readWords = 0;
  if (!checkedWordCount(readWidth, 64, readWords)) {
    failArrayValueQuery(state, destination,
                        "VPI array read exceeds host capacity", vpiSystem);
    return;
  }
  std::vector<uint64_t> &value = state->readValueScratch;
  std::vector<uint64_t> &unknown = state->readUnknownScratch;
  TALOS_RT_TRY {
    value.assign(readWords, 0);
    unknown.assign(readWords, 0);
  }
  TALOS_RT_CATCH_ALL {
    failArrayValueQuery(state, destination,
                        "VPI array read buffer is out of memory", vpiSystem);
    return;
  }
  if (talos_rt_read_design_slice(state->context, source->cursor,
                                 firstElement.selectionBitOffset, readWidth,
                                 value.data(), unknown.data()) != TALOS_RT_OK) {
    failArrayValueQuery(state, destination, "VPI array design read failed");
    return;
  }

  const size_t bytesPerElement =
      destination->format == vpiRawFourStateVal ? groups / 2 : groups;
  for (size_t element = 0; element != static_cast<size_t>(num); ++element) {
    const uint64_t firstBit = static_cast<uint64_t>(element) * elementStride;
    const size_t output = element * groups;
    auto valueBit = [&](uint64_t bit) {
      return logicBit(value, firstBit + bit);
    };
    auto unknownBit = [&](uint64_t bit) {
      return logicBit(unknown, firstBit + bit);
    };
    uint64_t low = 0;
    const unsigned lowBits = static_cast<unsigned>(
        std::min<uint64_t>(firstInfo.bit_width, uint64_t{64}));
    for (unsigned bit = 0; bit != lowBits; ++bit)
      if (valueBit(bit) && !unknownBit(bit))
        low |= uint64_t{1} << bit;
    if (signedElement)
      low = signExtendArrayElement(low, firstInfo.bit_width);
    switch (destination->format) {
    case vpiIntVal:
      destination->value.integers[element] = static_cast<PLI_INT32>(low);
      break;
    case vpiShortIntVal:
      destination->value.shortints[element] = static_cast<PLI_INT16>(low);
      break;
    case vpiLongIntVal:
      destination->value.longints[element] = static_cast<PLI_INT64>(low);
      break;
    case vpiTimeVal:
      destination->value.times[element] = {vpiSimTime,
                                           static_cast<PLI_UINT32>(low >> 32),
                                           static_cast<PLI_UINT32>(low), 0.0};
      break;
    case vpiRealVal:
    case vpiShortRealVal: {
      double real = 0;
      if (!decodeRealBits(&firstElement, elementVPIType, firstInfo.bit_width,
                          low, real)) {
        destination->value.rawvals = nullptr;
        return;
      }
      if (destination->format == vpiRealVal)
        destination->value.reals[element] = real;
      else
        destination->value.shortreals[element] = static_cast<float>(real);
      break;
    }
    case vpiVectorVal:
      for (size_t word = 0; word != groups; ++word) {
        uint32_t a = 0, b = 0;
        for (unsigned bit = 0; bit != 32; ++bit) {
          const uint64_t absolute = uint64_t{word} * 32 + bit;
          if (absolute >= firstInfo.bit_width)
            break;
          const bool v = valueBit(absolute);
          const bool u = unknownBit(absolute);
          a |= static_cast<uint32_t>(v != u) << bit;
          b |= static_cast<uint32_t>(u) << bit;
        }
        destination->value.vectors[output + word] = {a, b};
      }
      break;
    case vpiRawTwoStateVal:
    case vpiRawFourStateVal:
      for (size_t byte = 0; byte != bytesPerElement; ++byte) {
        uint8_t a = 0, b = 0;
        for (unsigned bit = 0; bit != 8; ++bit) {
          const uint64_t absolute = uint64_t{byte} * 8 + bit;
          if (absolute >= firstInfo.bit_width)
            break;
          const bool v = valueBit(absolute);
          const bool u = unknownBit(absolute);
          a |= static_cast<uint8_t>(v != u) << bit;
          b |= static_cast<uint8_t>(u) << bit;
        }
        destination->value.rawvals[output + byte] = a;
        if (destination->format == vpiRawFourStateVal)
          destination->value.rawvals[output + bytesPerElement + byte] = b;
      }
      break;
    default:
      break;
    }
  }
}

static bool acceptsArrayPutFormat(PLI_UINT32 format, PLI_INT32 type) {
  // The two specialized integer input layouts have different accepted
  // element types from array reads (lrm-2023.txt:73806–73811).
  switch (format) {
  case vpiShortIntVal:
    return type == vpiShortIntVar || type == vpiIntVar || type == vpiLongIntVar;
  case vpiLongIntVal:
    return type == vpiLongIntVar;
  default:
    return talos::reflection::acceptsVPIArrayValueFormat(format, type);
  }
}

static bool decodeArrayPutElement(VPIArraySection &section,
                                  const s_vpi_arrayvalue &input, size_t index,
                                  size_t groups, bool fourState,
                                  std::vector<uint64_t> &value,
                                  std::vector<uint64_t> &unknown) {
  const uint64_t width = section.info.bit_width;
  const PLI_INT32 type = section.first.exactVpiType;
  s_vpi_value scalar{};
  switch (input.format) {
  case vpiIntVal:
    scalar.format = vpiIntVal;
    scalar.value.integer = input.value.integers[index];
    break;
  case vpiShortIntVal:
    scalar.format = vpiIntVal;
    scalar.value.integer = input.value.shortints[index];
    break;
  case vpiLongIntVal:
    value[0] = static_cast<uint64_t>(input.value.longints[index]);
    return true;
  case vpiRealVal:
    scalar.format = vpiRealVal;
    scalar.value.real = input.value.reals[index];
    break;
  case vpiShortRealVal:
    scalar.format = vpiRealVal;
    scalar.value.real = input.value.shortreals[index];
    break;
  case vpiTimeVal:
    scalar.format = vpiTimeVal;
    scalar.value.time = &input.value.times[index];
    break;
  case vpiVectorVal:
    scalar.format = vpiVectorVal;
    scalar.value.vector = &input.value.vectors[index * groups];
    break;
  case vpiRawTwoStateVal:
  case vpiRawFourStateVal: {
    std::fill(value.begin(), value.end(), 0);
    std::fill(unknown.begin(), unknown.end(), 0);
    const bool rawFour = input.format == vpiRawFourStateVal;
    const size_t bytesPerPlane = rawFour ? groups / 2 : groups;
    const PLI_BYTE8 *aval = input.value.rawvals + index * groups;
    const PLI_BYTE8 *bval =
        rawFour && fourState ? aval + bytesPerPlane : nullptr;
    // Raw A and B groups are little-endian. Ignore the B group on a
    // two-state target (lrm-2023.txt:73783–73805,73845–73851).
    for (size_t byte = 0; byte < bytesPerPlane; ++byte) {
      const uint64_t a = static_cast<uint8_t>(aval[byte]);
      const uint64_t b = bval ? static_cast<uint8_t>(bval[byte]) : 0;
      const unsigned shift = (byte % 8) * 8;
      value[byte / 8] |= (a ^ b) << shift;
      unknown[byte / 8] |= b << shift;
    }
    maskValueWidth(value, width);
    maskValueWidth(unknown, width);
    return true;
  }
  default:
    setError(section.first.owner, "unsupported VPI array value format");
    return false;
  }
  if (!decodeValue(&section.first, &scalar, width, type, value, unknown))
    return false;
  if (!fourState)
    for (size_t limb = 0; limb < value.size(); ++limb) {
      value[limb] &= ~unknown[limb];
      unknown[limb] = 0;
    }
  return true;
}

extern "C" TALOS_VPI_EXPORT void vpi_put_value_array(vpiHandle opaque,
                                                     p_vpi_arrayvalue input,
                                                     PLI_INT32 *indices,
                                                     PLI_UINT32 num) {
  VPICallScope vpiCallScope;
  if (rejectCompiletfMutation(
          currentState(),
          "vpi_put_value_array is not available during compiletf"))
    return;
  __vpiHandle *array = validate(opaque);
  if (!array)
    return;
  VPIState *state = array->owner;
  talos_rt_context *context = state->context;
  if (!context->execution ||
      (context->execution->flags & TALOS_RT_EXECUTION_VPI_WRITE) == 0) {
    setError(state, "VPI mutation requires --vpi=full");
    return;
  }
  if (state->activeTimeReason == cbReadOnlySynch) {
    setError(state, "VPI writes are forbidden in the Postponed region");
    return;
  }
  if (!allowProtectedSource(array, "vpi_put_value_array") ||
      rejectUnavailableVariableValue(array))
    return;
  if (!input) {
    setError(state, "VPI array put has no value structure");
    return;
  }
  // The flags select only immediate puts, optional notification suppression,
  // and reuse of a single element (lrm-2023.txt:73865–73878).
  constexpr PLI_UINT32 validFlags = vpiNoDelay | vpiOneValue | vpiPropagateOff;
  if ((input->flags & ~validFlags) != 0) {
    setError(state, "VPI array put has invalid flags");
    return;
  }
  const PLI_INT32 kind = vpiTypeForHandle(array);
  if ((kind != vpiRegArray && kind != vpiNetArray) || array->dynamicObject ||
      array->frameActivation) {
    setError(state, "VPI array put requires a static unpacked variable or net");
    return;
  }
  VPIArraySection section;
  if (!resolveVPIArraySection(array, indices, num, section, vpiError))
    return;
  if (!acceptsArrayPutFormat(input->format, section.first.exactVpiType)) {
    setError(state, "VPI array put format does not match its element type");
    return;
  }
  if (!arrayValueCallerBuffer(input)) {
    setError(state, "VPI array put value buffer is null");
    return;
  }

  talos_rt_design_info_v1 root{};
  if (talos_rt_cached_design_info(context, array->cursor, &root) !=
          TALOS_RT_OK ||
      (root.kind != TALOS_RT_DESIGN_RECORD_NET &&
       root.kind != TALOS_RT_DESIGN_RECORD_STORAGE) ||
      selectsTaggedUnionMember(array)) {
    setError(state, "VPI array put has no writable design storage");
    return;
  }
  if ((root.capabilities & TALOS_RT_DESIGN_CAP_WRITE) == 0) {
    reportWriteFailure(state, root, TALOS_RT_PERMISSION_DENIED);
    return;
  }
  VPIFixedPropertyValue netType{};
  if (root.kind == TALOS_RT_DESIGN_RECORD_NET &&
      talos_rt_cached_vpi_fixed_property(context, array->cursor, vpiNetType,
                                         &netType) == TALOS_RT_OK &&
      netType.payload == vpiNettypeNet) {
    setError(state, "VPI cannot write a select of a user-defined net");
    return;
  }
  const uint64_t width = section.info.bit_width;
  uint64_t offset = section.first.selectionBitOffset;
  if (width == 0 || width > section.stride || offset > root.bit_width ||
      width > root.bit_width - offset ||
      num - 1 > (root.bit_width - offset - width) / section.stride) {
    setError(state, "VPI array put has an invalid storage range", vpiInternal);
    return;
  }
  talos_rt_design_type_info_v1 shape{};
  if (talos_rt_cached_design_type_info(context, {section.info.type_offset},
                                       &shape) != TALOS_RT_OK) {
    setError(state, "VPI array put has no element type metadata", vpiInternal);
    return;
  }
  const bool fourState = !context->twoState() &&
                         (shape.flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
  const bool oneValue = (input->flags & vpiOneValue) != 0;
  const size_t inputElements = oneValue ? 1 : num;
  size_t groups = 0, inputCount = 0, limbs = 0, decodedLimbs = 0;
  if (!arrayValueGroups(input->format, width, groups) ||
      !checkedArrayProduct(groups, inputElements, inputCount) ||
      !checkedWordCount(width, 64, limbs) ||
      !checkedArrayProduct(limbs, inputElements, decodedLimbs)) {
    setError(state, "VPI array put exceeds host capacity", vpiSystem);
    return;
  }
  if (input->format == vpiTimeVal)
    for (size_t index = 0; index < inputElements; ++index)
      if (input->value.times[index].type != vpiSimTime) {
        setError(state, "vpiTimeVal write requires vpiSimTime");
        return;
      }
  const DesignWritePropagation propagation =
      (input->flags & vpiPropagateOff) != 0 ? DesignWritePropagation::Suppress
                                            : DesignWritePropagation::Notify;
  TALOS_RT_TRY {
    // Decode before publishing any part of the section. In particular, a
    // malformed value for a later element must not write the earlier ones.
    std::vector<uint64_t> value(limbs), unknown(limbs);
    std::vector<uint64_t> decodedValues(decodedLimbs);
    std::vector<uint64_t> decodedUnknowns(decodedLimbs);
    for (size_t index = 0; index < inputElements; ++index) {
      if (!decodeArrayPutElement(section, *input, index, groups, fourState,
                                 value, unknown))
        return;
      std::copy(value.begin(), value.end(),
                decodedValues.data() + index * limbs);
      std::copy(unknown.begin(), unknown.end(),
                decodedUnknowns.data() + index * limbs);
    }

    ContextTransaction transaction(context);
    bool connected = false;
    uint64_t stateOffset = 0;
    if (root.kind == TALOS_RT_DESIGN_RECORD_NET) {
      talos_rt_status status =
          talos_rt_design_state_offset(context, array->cursor, 0, &stateOffset);
      if (status == TALOS_RT_OK)
        status = talos_rt_design_net_is_connected(
            context, stateOffset, stateOffset + root.bit_width, &connected);
      if (status == TALOS_RT_OK && connected)
        status = talos_rt_validate_net_array_deposit(
            context, stateOffset + offset, section.stride, width, num);
      if (status != TALOS_RT_OK) {
        reportWriteFailure(state, root, status);
        return;
      }
    }

    if (connected) {
      for (size_t index = 0; index < num; ++index, offset += section.stride) {
        const size_t source = oneValue ? 0 : index * limbs;
        if (!writeSelection(state, array->cursor, offset,
                            decodedValues.data() + source,
                            decodedUnknowns.data() + source, width, propagation,
                            VPINetDepositScope::ArrayElement))
          return;
      }
      return;
    }

    // Plain storage needs just one publication. Preserve any padding between
    // elements as well as the values outside the section.
    const uint64_t sectionWidth = (num - 1) * section.stride + width;
    size_t sectionLimbs = 0;
    if (!checkedWordCount(sectionWidth, 64, sectionLimbs)) {
      setError(state, "VPI array put exceeds host capacity", vpiSystem);
      return;
    }
    value.assign(sectionLimbs, 0);
    unknown.assign(sectionLimbs, 0);
    if (section.stride != width &&
        talos_rt_read_design_slice(context, array->cursor, offset, sectionWidth,
                                   value.data(),
                                   unknown.data()) != TALOS_RT_OK) {
      setError(state, "VPI array put could not read its storage padding");
      return;
    }
    for (size_t index = 0; index < num; ++index) {
      const size_t source = oneValue ? 0 : index * limbs;
      const uint64_t bit = index * section.stride;
      depositBits(value, bit, decodedValues.data() + source, width);
      depositBits(unknown, bit, decodedUnknowns.data() + source, width);
    }
    if (!writeSelection(state, array->cursor, offset, value.data(),
                        unknown.data(), sectionWidth, propagation))
      return;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI array write buffer", vpiSystem);
  }
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_handle_multi(PLI_INT32 type,
                                                       vpiHandle first,
                                                       vpiHandle second, ...) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return nullptr;
  __vpiHandle *firstHandle = findHandle(first);
  __vpiHandle *secondHandle = findHandle(second);
  if (type != vpiInterModPath || !firstHandle || !secondHandle)
    return nullptr;
  if (!allowProtectedSource(firstHandle, "vpi_handle_multi") ||
      !allowProtectedSource(secondHandle, "vpi_handle_multi"))
    return nullptr;
  if (firstHandle->kind != VPIHandleKind::Object ||
      secondHandle->kind != VPIHandleKind::Object ||
      (firstHandle->form != VPIObjectForm::Design &&
       firstHandle->form != VPIObjectForm::Indexed) ||
      (secondHandle->form != VPIObjectForm::Design &&
       secondHandle->form != VPIObjectForm::Indexed) ||
      (vpiTypeForHandle(firstHandle) != vpiPort &&
       vpiTypeForHandle(firstHandle) != vpiPortBit) ||
      (vpiTypeForHandle(secondHandle) != vpiPort &&
       vpiTypeForHandle(secondHandle) != vpiPortBit)) {
    setError(state, "VPI intermodule path requires port or port-bit handles");
    return nullptr;
  }
  TALOS_RT_TRY {
    std::vector<VPIInterModPathEndpoint> ports{
        interModPathEndpointFor(*firstHandle),
        interModPathEndpointFor(*secondHandle)};
    if (sameInterModPathEndpoint(ports[0], ports[1])) {
      setError(state, "VPI intermodule path requires distinct endpoints");
      return nullptr;
    }
    talos_rt_design_info_v1 firstInfo{};
    talos_rt_design_info_v1 secondInfo{};
    if (!infoFor(firstHandle, firstInfo) || !infoFor(secondHandle, secondInfo))
      return nullptr;
    if (firstInfo.kind != TALOS_RT_DESIGN_RECORD_PORT ||
        secondInfo.kind != TALOS_RT_DESIGN_RECORD_PORT ||
        firstInfo.bit_width == 0 ||
        firstInfo.bit_width != secondInfo.bit_width ||
        (firstInfo.capabilities & TALOS_RT_DESIGN_CAP_PORT_OUTPUT) == 0 ||
        (secondInfo.capabilities & TALOS_RT_DESIGN_CAP_PORT_INPUT) == 0) {
      setError(
          state,
          "VPI intermodule path requires same-width output and input ports");
      return nullptr;
    }
    return makeInterModPathHandle(state, ports);
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI intermodule-path endpoints",
             vpiSystem);
    return nullptr;
  }
}

extern "C" TALOS_VPI_EXPORT PLI_BYTE8 *vpi_mcd_name(PLI_UINT32 descriptor) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return nullptr;
  TALOS_RT_TRY {
    ContextMutexLock lock(state->context);
    std::string_view name;
    if (!talos_rt_file_name_unlocked(state->context, descriptor, name)) {
      setError(state, "invalid or non-single-channel VPI file descriptor");
      return nullptr;
    }
    state->fileNameScratch.assign(name);
    return state->fileNameScratch.data();
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI file name result is out of memory", vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not retrieve VPI file name", vpiInternal);
    return nullptr;
  }
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_handle_by_index(vpiHandle object,
                                                          PLI_INT32 index) {
  VPICallScope vpiCallScope;
  return handleByIndices(object, 1, &index);
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_handle_by_multi_index(
    vpiHandle object, PLI_INT32 count, PLI_INT32 *indices) {
  VPICallScope vpiCallScope;
  return handleByIndices(object, count, indices);
}

namespace {

// SV_COV_MODULE (IEEE 1800-2023 40.3.2.1): the instance itself, without the
// instances below it.
constexpr int32_t svCovModule = 10;

// IEEE 1800-2023 40.5.1: the SV_COV_* coverage type of a VPI coverage type.
std::optional<int32_t> coverageTypeFor(PLI_INT32 type) {
  switch (type) {
  case vpiAssertCoverage:
    return 20;
  case vpiFsmStateCoverage:
    return 21;
  case vpiStatementCoverage:
    return 22;
  case vpiToggleCoverage:
    return 23;
  default:
    return std::nullopt;
  }
}

// IEEE 1800-2023 40.5.3: start, stop, reset or check coverage of an instance
// as $coverage_control does. Statement, toggle and FSM coverage are
// controllable only per instance.
PLI_INT32 controlCoverage(VPIState *state, int32_t control, PLI_INT32 type,
                          vpiHandle object) {
  std::optional<int32_t> coverageType = coverageTypeFor(type);
  if (!coverageType) {
    setError(state, "VPI coverage control has an invalid coverage type");
    return 0;
  }
  __vpiHandle *handle = validate(object);
  if (!handle)
    return 0;
  PLI_INT32 objectType = vpiTypeForHandle(handle);
  if (objectType != vpiModule && objectType != vpiInterface &&
      objectType != vpiProgram) {
    setError(state, "VPI coverage control of this object is not supported",
             vpiNotice);
    return 0;
  }
  std::string path;
  if (!nameFor(handle, path))
    return 0;
  uint64_t scopeID = 0;
  int32_t status = 0;
  if (talos_rt_coverage_scope_for_path(state->context, path, scopeID) !=
          TALOS_RT_OK ||
      talos_rt_v1_coverage_control_instance(state->context, control,
                                            *coverageType, svCovModule, scopeID,
                                            &status) != TALOS_RT_OK) {
    setError(state, "VPI coverage control found no coverage for the instance",
             vpiNotice);
    return 0;
  }
  return status > 0 ? 1 : 0;
}

// IEEE 1800-2023 40.5.3: save or merge coverage as $coverage_save and
// $coverage_merge do.
PLI_INT32 persistCoverage(VPIState *state, bool save, PLI_INT32 type,
                          const char *name) {
  std::optional<int32_t> coverageType = coverageTypeFor(type);
  if (!coverageType || !name) {
    setError(state, "VPI coverage persistence has an invalid argument");
    return 0;
  }
  ManagedExecutionScope managed(state->context);
  talos_rt_gc_lane_v1 *lane = managed.getLane();
  talos_rt_string_v1 string = 0;
  int32_t status = 0;
  if (managed.getStatus() != TALOS_RT_OK || !lane ||
      talos_rt_v1_string_create(lane, name, std::strlen(name), &string) !=
          TALOS_RT_OK ||
      (save ? talos_rt_v1_coverage_database_save(state->context, *coverageType,
                                                 string, &status)
            : talos_rt_v1_coverage_database_merge(state->context, *coverageType,
                                                  string, &status)) !=
          TALOS_RT_OK) {
    setError(state, "VPI coverage persistence failed", vpiNotice);
    return 0;
  }
  return status > 0 ? 1 : 0;
}

} // namespace

void talos_rt_vpi_run_time_error(talos_rt_context *context,
                                 const char *message) noexcept {
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  // Callbacks run only on the thread that owns the VPI binding.
  if (!state || state != currentState() || state->runTimeErrorCallbacks == 0 ||
      state->deliveringErrorCallbacks)
    return;
  TALOS_RT_TRY {
    const std::string previousMessage = state->errorMessage;
    const std::string previousCode = state->errorCode;
    const int previousLevel = state->errorLevel;
    setError(state, message, vpiError, "TALOS_SIM");
    deliverErrorCallbacks(state, cbError);
    state->errorMessage = previousMessage;
    state->errorCode = previousCode;
    state->errorLevel = previousLevel;
  }
  TALOS_RT_CATCH_ALL {}
}

void talos_rt_vpi_signal_poll_unlocked(talos_rt_context *context) noexcept {
#if TALOS_RT_VPI_SIGNALS
  if (pendingVPISignals.load(std::memory_order_relaxed) == 0)
    return;
  if (!context->nextVPITimeCallback ||
      *context->nextVPITimeCallback > context->schedulerTime)
    context->nextVPITimeCallback = context->schedulerTime;
#else
  (void)context;
#endif
}

void talos_rt_vpi_reset_starting(talos_rt_context *context) noexcept {
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  if (!state || state != currentState() || state->resetStarting)
    return;
  state->resetStarting = true;
  (void)dispatchOutsideCall(state, cbStartOfReset);
  state->resetStarting = false;
#if TALOS_RT_VPI_SIGNALS
  // The next run starts from the actions this one inherited.
  setWatchedSignalActions(state, false);
#endif
}

void talos_rt_vpi_reset_failed(talos_rt_context *context) noexcept {
#if TALOS_RT_VPI_SIGNALS
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  if (state && state == currentState())
    setWatchedSignalActions(state, true);
#else
  (void)context;
#endif
}

bool talos_rt_vpi_signals_pending() noexcept {
#if TALOS_RT_VPI_SIGNALS
  return pendingVPISignals.load(std::memory_order_relaxed) != 0;
#else
  return false;
#endif
}

void talos_rt_vpi_interactive_scope_changed(talos_rt_context *context,
                                            const std::string &path) noexcept {
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  if (state && state == currentState() && state->announceInteractiveScope)
    state->announceInteractiveScope(state, path);
}

void talos_rt_vpi_termination_reached(talos_rt_context *context) noexcept {
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  if (!state || state != currentState() || state->callbackDepth != 0)
    return;
  if (state->interactivePending) {
    state->interactivePending = false;
    deliverInteractive(state);
  }
  if (state->pendingReset)
    performPendingReset(state);
}

bool talos_rt_vpi_termination_pending(
    const talos_rt_context *context) noexcept {
  const auto *state =
      context ? static_cast<const VPIState *>(context->vpiState) : nullptr;
  return state && (state->interactivePending || state->pendingReset);
}

void talos_rt_vpi_stop_requested(talos_rt_context *context) noexcept {
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  if (!state || state != currentState() || state->interactive)
    return;
  // IEEE 1800-2023 38.4: vpiStop executes $stop upon return of the
  // application routine; $stop itself ends its process first (20.2). Both
  // reach the scheduler's stop through the termination latch; final
  // procedures and cbEndOfSimulation are already past it.
  if (state->context->schedulerRunningFinals ||
      state->phase == VPIPhase::EndSimulation ||
      state->phase == VPIPhase::Ended) {
    deliverInteractive(state);
    return;
  }
  state->interactivePending = true;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_control(PLI_INT32 operation, ...) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return 0;
  va_list arguments;
  va_start(arguments, operation);
  PLI_INT32 result = 0;
  switch (operation) {
  case vpiStop:
  case vpiFinish: {
    uint32_t diagnostic = static_cast<uint32_t>(va_arg(arguments, PLI_INT32));
    // IEEE 1800-2023 36.10.2 (lines 65189–65209) restricts startup and
    // sizetf. During compiletf, defer $stop or $finish until the application
    // routine returns (38.4, lines 71257–71266), before time-zero processes.
    if (state->phase == VPIPhase::CompilingSystemTasks &&
        state->activeUserTask != UINT32_MAX) {
      state->compiletfTermination = VPIState::CompiletfTermination{
          operation, diagnostic};
      result = 1;
      break;
    }
    talos_rt_status status =
        operation == vpiFinish
            ? talos_rt_v1_scheduler_finish(state->context, diagnostic)
            : talos_rt_v1_scheduler_stop(state->context, diagnostic);
    result = status == TALOS_RT_OK;
    if (!result)
      setError(state, "VPI simulation control failed");
    break;
  }
  case vpiCoverageStart:
  case vpiCoverageStop:
  case vpiCoverageReset:
  case vpiCoverageCheck: {
    PLI_INT32 type = va_arg(arguments, PLI_INT32);
    vpiHandle object = va_arg(arguments, vpiHandle);
    result = controlCoverage(state, operation - vpiCoverageStart, type, object);
    break;
  }
  case vpiCoverageSave:
  case vpiCoverageMerge: {
    PLI_INT32 type = va_arg(arguments, PLI_INT32);
    const char *name = va_arg(arguments, const char *);
    result = persistCoverage(state, operation == vpiCoverageSave, type, name);
    break;
  }
  case vpiReset: {
    // IEEE 1800-2023 38.4: $reset (D.8) runs with the stop, reset and
    // diagnostic values "upon return of the application routine". As for
    // $reset itself, a zero stop_value enters (and at once leaves) the
    // interactive mode after the reset; no diagnostics are displayed.
    PLI_INT32 stopValue = va_arg(arguments, PLI_INT32);
    PLI_INT32 resetValue = va_arg(arguments, PLI_INT32);
    PLI_INT32 diagnostics = va_arg(arguments, PLI_INT32);
    (void)diagnostics;
#if defined(__EMSCRIPTEN__)
    (void)stopValue;
    (void)resetValue;
    setError(state, "VPI reset is not available on this platform");
    break;
#else
    if (state->resetStarting || state->pendingReset) {
      setError(state, "VPI reset is already in progress");
      break;
    }
    state->pendingReset = VPIState::PendingReset{
        resetValue, stopValue == 0, state->callbackDepth != 0};
    refreshCallbackIngress(state);
    result = 1;
    // From an imported task or function, the termination latch ends the
    // calling process once the call returns (20.2), and the scheduler then
    // resets instead of running final procedures. Final procedures and
    // cbEndOfSimulation are already past the latch, so a reset requested from
    // there (or before the simulation starts) runs now.
    if (state->pendingReset->fromCallback)
      break;
    if (state->phase == VPIPhase::Running &&
        !state->context->schedulerRunningFinals &&
        talos_rt_v1_scheduler_finish(state->context, 0) == TALOS_RT_OK)
      break;
    performPendingReset(state);
    result = 0;
    break;
#endif
  }
  case vpiSetInteractiveScope: {
    // IEEE 1800-2023 38.4: the interactive scope changes at once to a scope
    // (37.12) with a hierarchical name, the one $scope (D.11) sets and
    // $showscopes and $showvars (D.12, D.13) list.
    vpiHandle scope = va_arg(arguments, vpiHandle);
    __vpiHandle *handle = scope ? validate(scope) : nullptr;
    PLI_INT32 type = handle ? vpi_get(vpiType, scope) : 0;
    bool isScope = false;
    switch (type) {
    case vpiModule:
    case vpiInterface:
    case vpiProgram:
    case vpiPackage:
    case vpiTask:
    case vpiFunction:
    case vpiNamedBegin:
    case vpiNamedFork:
    case vpiGenScope:
    case vpiClockingBlock:
    case vpiClassDefn:
      isScope = true;
      break;
    default:
      // An unnamed begin, fork, for or foreach may be a scope too (37.12
      // details 1-2), but has no hierarchical name for $showscopes to use.
      break;
    }
    const char *name = isScope ? vpi_get_str(vpiFullName, scope) : nullptr;
    if (!name) {
      setError(state, "VPI interactive scope must be a named scope handle");
      break;
    }
    TALOS_RT_TRY {
      ContextMutexLock lock(state->context);
      state->context->interactiveScope = name;
      result = 1;
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "VPI interactive scope is out of memory", vpiSystem);
      break;
    }
    // obj is the application's own handle. A change made from such a callback
    // delivers none.
    if (state->scopeChangeCallbacks != 0 && !state->deliveringScopeChange) {
      state->deliveringScopeChange = true;
      (void)dispatchOutsideCall(state, cbInteractiveScopeChange, scope);
      state->deliveringScopeChange = false;
    }
    break;
  }
  default:
    setError(state, "VPI control operation is not supported");
    break;
  }
  va_end(arguments);
  return result;
}

extern "C" talos_rt_status
talos_rt_vpi_bind_static_change_target(talos_rt_context *context, void *object,
                                       int32_t format,
                                       VPIStaticChangeTarget *out) {
  if (out)
    *out = {};
  if (!context || !object || !out)
    return TALOS_RT_INVALID_ARGUMENT;
  auto *state = currentState();
  if (!state || state->context != context || context->vpiState != state)
    return TALOS_RT_INVALID_LIFECYCLE;
  auto *handle = findHandle(static_cast<vpiHandle>(object));
  if (!handle || handle->owner != state ||
      handle->kind != VPIHandleKind::Object)
    return TALOS_RT_INVALID_HANDLE;
  // Automatic declarations and their indexed descendants retain a frame
  // identity, even when their current value happens to fit a machine word.
  if (handle->frameActivation || handle->localDeclarationID ||
      handle->allocationScheme == vpiAutomaticScheme)
    return TALOS_RT_PERMISSION_DENIED;
  if ((handle->form != VPIObjectForm::Design &&
       handle->form != VPIObjectForm::Indexed) ||
      handle->dynamicObject || handle->logicalProcess ||
      handle->expressionFrameActivation)
    return TALOS_RT_TIER_UNAVAILABLE;
  if (!allowProtectedSource(handle, "vpi_register_cb"))
    return TALOS_RT_PERMISSION_DENIED;
  talos_rt_design_info_v1 original{};
  if (!infoFor(handle, original))
    return TALOS_RT_INVALID_HANDLE;
  if (original.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL)
    return TALOS_RT_PERMISSION_DENIED;
  VPIExpressionInfo expression{};
  const bool staticSelect =
      isSourceSelection(handle, &expression) && expression.constantSelect;
  if (!staticSelect && original.kind != TALOS_RT_DESIGN_RECORD_STORAGE &&
      original.kind != TALOS_RT_DESIGN_RECORD_NET)
    return TALOS_RT_TIER_UNAVAILABLE;
  auto *policy = valuePolicyFor(handle);
  VPIValueSource source{};
  if (!policy || !valueSourceFor(handle, *policy, source))
    return TALOS_RT_TIER_UNAVAILABLE;
  if (source.info.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL)
    return TALOS_RT_PERMISSION_DENIED;
  if (source.primitiveValue || source.exactType == vpiClassVar ||
      !valueRequirementsSatisfied(handle, source, *policy) ||
      (source.policy != policy &&
       !valueRequirementsSatisfied(handle, source, *source.policy)))
    return TALOS_RT_TIER_UNAVAILABLE;
  int32_t closest = vpiObjTypeVal;
  if (!resolveObjectTypeValueFormat(handle, source, closest) ||
      closest == vpiRealVal || closest == vpiStringVal)
    return TALOS_RT_TIER_UNAVAILABLE;
  if (format == vpiObjTypeVal)
    format = closest;
  switch (format) {
  case vpiSuppressVal:
  case vpiBinStrVal:
  case vpiOctStrVal:
  case vpiDecStrVal:
  case vpiHexStrVal:
  case vpiScalarVal:
  case vpiIntVal:
  case vpiRealVal:
  case vpiStringVal:
  case vpiTimeVal:
  case vpiVectorVal:
    break;
  case vpiStrengthVal:
    return TALOS_RT_TIER_UNAVAILABLE;
  default:
    return TALOS_RT_INVALID_ARGUMENT;
  }
  if (format != vpiSuppressVal &&
      !talos::reflection::acceptsVPIValueFormat(*source.policy, format))
    return TALOS_RT_INVALID_ARGUMENT;
  auto backing = source.cursor;
  uint64_t selectedOffset = source.selectionBitOffset;
  bool isNet = source.info.kind == TALOS_RT_DESIGN_RECORD_NET;
  if (staticSelect) {
    // A constant packed selection observes the backing value's span while
    // retaining its own callback handle and format (38.36.1, lines 74042–74048).
    VPISelectedSpan span{};
    if (selectedObjectSpan(handle, source, source.info.bit_width, false,
                           span) != TALOS_RT_OK)
      return TALOS_RT_TIER_UNAVAILABLE;
    if (span.info.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL)
      return TALOS_RT_PERMISSION_DENIED;
    backing = span.cursor;
    selectedOffset = span.offset;
    isNet = span.info.kind == TALOS_RT_DESIGN_RECORD_NET;
  }
  VPIStaticChangeTarget target;
  if (talos_rt_design_state_location(context, backing,
                                     &target.rootStateOffset, &target.rootWidth,
                                     &target.fourState) != TALOS_RT_OK)
    return TALOS_RT_TIER_UNAVAILABLE;
  if (!source.info.bit_width || selectedOffset > target.rootWidth ||
      source.info.bit_width > target.rootWidth - selectedOffset)
    return TALOS_RT_INVALID_HANDLE;
  // The publication and delivery carry root widths and offsets as 32 bits.
  if (target.rootWidth > UINT32_MAX)
    return TALOS_RT_TIER_UNAVAILABLE;
  target.object = backing;
  target.selectedOffset = target.rootStateOffset + selectedOffset;
  target.selectedWidth = source.info.bit_width;
  target.objectType = source.exactType;
  target.valueFormat = format;
  target.isSigned = valueSigned(handle, source);
  target.isNet = isNet;
  *out = target;
  return TALOS_RT_OK;
}

namespace {

// Read `width` (at most 64) state bits at absolute bit `offset`.
bool readValueChangeSpan(VPIState *state, uint64_t offset, uint64_t width,
                         uint64_t &value, uint64_t &unknown) {
  auto *context = state->context;
  if (!context->execution || !width || width > 64 ||
      offset > context->execution->state_bit_count ||
      width > context->execution->state_bit_count - offset)
    return false;
  auto read = [&](const auto &plane, uint64_t &out) {
    const uint64_t word = offset / 64;
    const unsigned shift = offset % 64;
    if (word >= plane.size())
      return false;
    out = plane[word] >> shift;
    if (shift && width > 64 - shift) {
      if (word + 1 >= plane.size())
        return false;
      out |= plane[word + 1] << (64 - shift);
    }
    if (width != 64)
      out &= (uint64_t{1} << width) - 1;
    return true;
  };
  unknown = 0;
  return read(context->stateValue, value) &&
         (context->twoState() || read(context->stateUnknown, unknown));
}

// Read `width` (above 64) state bits at absolute bit `offset` into `value`
// and `unknown` (each (width + 63) / 64 words, bits above the width clear).
bool readWideValueChangeSpan(VPIState *state, uint64_t offset, uint64_t width,
                             uint64_t *value, uint64_t *unknown) {
  auto *context = state->context;
  if (!context->execution || width <= 64 ||
      offset > context->execution->state_bit_count ||
      width > context->execution->state_bit_count - offset)
    return false;
  const size_t count = (width + 63) / 64;
  auto read = [&](const auto &plane, uint64_t *out) {
    for (size_t limb = 0; limb != count; ++limb) {
      const uint64_t bit = offset + limb * 64;
      const uint64_t word = bit / 64;
      const unsigned shift = bit % 64;
      const uint64_t bits = std::min<uint64_t>(64, width - limb * 64);
      if (word >= plane.size())
        return false;
      uint64_t part = plane[word] >> shift;
      if (shift && bits > 64 - shift) {
        if (word + 1 >= plane.size())
          return false;
        part |= plane[word + 1] << (64 - shift);
      }
      out[limb] = bits == 64 ? part : part & ((uint64_t{1} << bits) - 1);
    }
    return true;
  };
  if (!read(context->stateValue, value))
    return false;
  if (context->twoState())
    std::fill(unknown, unknown + count, uint64_t{0});
  else if (!read(context->stateUnknown, unknown))
    return false;
  return true;
}

// The watch of the last registration is gone: forget the span.
void resetValueChangeSpan(VPIValueChangeRoot &root) {
  root.spanStart = root.spanEnd = 0;
  root.value = root.unknown = 0;
  std::vector<uint64_t>().swap(root.wide);
}

// Snapshot the current value of root bits [start, end) as the root's span.
// Bits the span already covered restart from their current value too; the
// caller captures the old span first, so the old snapshot equals it.
bool snapshotValueChangeSpan(VPIState *state, VPIValueChangeRoot &root,
                             const talos_rt_design_cursor_v1 &object,
                             uint64_t start, uint64_t end) {
  const uint64_t width = end - start;
  if (width > 64) {
    const size_t count = (width + 63) / 64;
    std::vector<uint64_t> planes(4 * count, 0);
    if (talos_rt_read_design_slice(state->context, object, start, width,
                                   planes.data() + 2 * count,
                                   planes.data() + 3 * count) != TALOS_RT_OK)
      return false;
    std::copy(planes.begin() + 2 * count, planes.end(), planes.begin());
    root.wide = std::move(planes);
  } else if (talos_rt_read_design_slice(state->context, object, start, width,
                                        &root.value,
                                        &root.unknown) != TALOS_RT_OK) {
    return false;
  }
  root.spanStart = start;
  root.spanEnd = end;
  return true;
}

vpiHandle valueChangeObject(VPIState *state, VPIValueChangeBinding &binding) {
  if (binding.exposedToken && state->handles.lookup(binding.exposedToken))
    return reinterpret_cast<vpiHandle>(binding.exposedToken);
  TALOS_RT_TRY {
    auto object = std::make_unique<__vpiHandle>(binding.object);
    object->changeBinding.reset();
    auto handle = keepHandle(state, std::move(object));
    binding.exposedToken = reinterpret_cast<uintptr_t>(handle);
    return handle;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not recover callback object handle", vpiSystem);
    return nullptr;
  }
}

// talos_rt_context::vpiNBAHandoffRoot: whether `staticRoot` belongs to a root
// first watched in the current time slot from code that may run beneath
// generated code (VPIState::watchHandoffRoots).
bool nbaHandoffRoot(const talos_rt_context *context, uint32_t staticRoot) {
  const auto *state = static_cast<const VPIState *>(context->vpiState);
  if (!state || state->watchHandoffTime != context->schedulerTime)
    return false;
  for (uint64_t alias : state->watchHandoffRoots) {
    auto found = state->valueChangeRoots.find(alias);
    if (found != state->valueChangeRoots.end() && found->second &&
        std::find(found->second->watchedRoots.begin(),
                  found->second->watchedRoots.end(),
                  staticRoot) != found->second->watchedRoots.end())
      return true;
  }
  return false;
}

vpiHandle registerValueChangeCallback(VPIState *state, p_cb_data data) {
  if (!requireState()) {
    if (state->phase == VPIPhase::StartupRestricted)
      state->unsupportedStartup = true;
    return nullptr;
  }
  if (state->phase == VPIPhase::EndSimulation ||
      state->phase == VPIPhase::Ended || !data->obj || !data->time ||
      !data->value ||
      (data->time->type != vpiSimTime &&
       data->time->type != vpiScaledRealTime &&
       data->time->type != vpiSuppressTime)) {
    setError(state, "value-change callback requires a live object, value "
                    "format and time type before simulation ends");
    return nullptr;
  }
  ContextMutexLock lock(state->context);
  VPIStaticChangeTarget target;
  const auto status = talos_rt_vpi_bind_static_change_target(
      state->context, data->obj, data->value->format, &target);
  if (status != TALOS_RT_OK) {
    setError(state,
             status == TALOS_RT_PERMISSION_DENIED
                 ? "value-change callback target is not permitted"
                 : "value-change callback target or format is unavailable");
    return nullptr;
  }
  const auto *execution = state->context->execution;
  const bool sourceRun =
      execution && (execution->flags & TALOS_RT_EXECUTION_REQUIRE_BYTECODE) &&
      !(execution->flags & TALOS_RT_EXECUTION_DPI_EXPORTS);
  const bool observedRun =
      execution &&
      (execution->flags & TALOS_RT_EXECUTION_VPI_PUBLISHING_WRITERS);
  // The native writer index describes resolved net writes, including
  // collapsed aliases. The same root subscription consumes publications
  // from those retained source writers and the runtime net resolver
  // (IEEE 1800-2023 38.36.1, lines 74040–74048).
  if (!sourceRun && !observedRun) {
    setError(state, "value-change callback needs certified publishing writers "
                    "or a bytecode run without exported DPI routines");
    return nullptr;
  }
  auto *source = findHandle(data->obj);
  if (!source)
    return nullptr;
  VPIValueChangeRegistration record;
  record.callback.reason = cbValueChange;
  record.callback.routine = data->cb_rtn;
  record.callback.userData = data->user_data;
  record.callback.time.type = data->time->type;
  record.target = target;
  record.requestedFormat = data->value->format;
  if (data->time->type == vpiScaledRealTime) {
    int32_t precision = 0;
    auto scope = timeScopeFor(source);
    if (!scope || !globalTimeExponent(state, precision)) {
      setError(state, "callback object timescale is unavailable");
      return nullptr;
    }
    record.callback.ticksPerUnit =
        std::pow(10.0L, static_cast<long double>(scope->timeUnit) - precision);
  }
  if (propertyFor(source, vpiArrayMember) && isIndexedArrayMember(source)) {
    bool indexed = false;
    for (auto step = source->selectionSteps.rbegin();
         step != source->selectionSteps.rend(); ++step)
      if (step->arrayDimension) {
        if (step->index < INT32_MIN || step->index > INT32_MAX)
          break;
        record.callback.index = static_cast<PLI_INT32>(step->index);
        indexed = true;
        break;
      }
    if (!indexed) {
      setError(state, "callback array-member index is unavailable");
      return nullptr;
    }
  }
  struct Rollback {
    VPIState *state;
    VPIValueChangeRoot *root = nullptr;
    uint64_t id = 0;
    uintptr_t token = 0;
    bool counted = false, demand = false, committed = false;
    ~Rollback() {
      if (committed)
        return;
      if (token)
        state->handles.recycleCallback(token);
      if (id)
        state->valueChanges.remove(id);
      if (root) {
        if (counted)
          --root->registrations;
        if (!root->registrations) {
          talos_rt_unregister_signal_wait_unlocked(state->context,
                                                   root->subscriptions);
          resetValueChangeSpan(*root);
        }
      }
      if (demand)
        releaseObservationDemand(state, cbValueChange);
    }
  } rollback{state};
  TALOS_RT_TRY {
    // Code that publishes the watched bits and then drives a VPI-writable
    // gate's site in the same activation moves to bytecode first: this
    // callback may give that gate delays (38.32) between the two.
    if (talos_rt_vpi_gate_watch_unlocked(state->context, target.selectedOffset,
                                         target.selectedWidth) != TALOS_RT_OK) {
      setError(state,
               "value-change callback could not move the code that drives a "
               "VPI-writable gate after the watched object to bytecode",
               vpiSystem);
      return nullptr;
    }
    auto &binding = source->changeBinding;
    if (!binding || binding->target.object.offset != target.object.offset ||
        binding->target.selectedOffset != target.selectedOffset ||
        binding->target.selectedWidth != target.selectedWidth ||
        binding->target.objectType != target.objectType) {
      auto created = std::make_shared<VPIValueChangeBinding>();
      created->object = *source;
      created->object.changeBinding.reset();
      created->exposedToken = source->token;
      created->target = target;
      binding = std::move(created);
    }
    record.binding = binding;
    auto &ownedRoot = state->valueChangeRoots[target.rootStateOffset];
    if (!ownedRoot) {
      ownedRoot = std::make_unique<VPIValueChangeRoot>();
      ownedRoot->offset = target.rootStateOffset;
      ownedRoot->width = target.rootWidth;
    }
    auto &root = *ownedRoot;
    rollback.root = &root;
    if (root.width != target.rootWidth || root.registrations == UINT32_MAX) {
      setError(state,
               "callback root geometry or registration capacity exhausted");
      return nullptr;
    }
    // The span after this registration: the union of the registrations'
    // selected ranges (relative to the root).
    const uint64_t relStart = target.selectedOffset - target.rootStateOffset;
    const uint64_t relEnd = relStart + target.selectedWidth;
    uint64_t spanStart = relStart, spanEnd = relEnd;
    bool newSpan = !root.registrations;
    if (root.registrations &&
        (relStart < root.spanStart || relEnd > root.spanEnd)) {
      spanStart = std::min(relStart, root.spanStart);
      spanEnd = std::max(relEnd, root.spanEnd);
      newSpan = true;
    }
    if (!root.registrations) {
      if (observedRun && state->phase == VPIPhase::Running &&
          !watchCanBeginUnlocked(state->context)) {
        setError(state, "register a new native value-change watch at a "
                        "simulation boundary");
        return nullptr;
      }
      const uint64_t global = talos_rt_stable_handle_encode(
          TALOS_RT_STABLE_HANDLE_GLOBAL, 0, root.offset);
      const uint64_t canonical = talos_rt_canonical_state_handle_unlocked(
          state->context, root.offset, root.width);
      if (global == UINT64_MAX || canonical == UINT64_MAX ||
          !talos_rt_register_vpi_signal_subscription_unlocked(
              state->context, global, root.width, root.offset,
              root.subscriptions) ||
          (canonical != global &&
           !talos_rt_register_vpi_signal_subscription_unlocked(
               state->context, canonical, root.width, root.offset,
               root.subscriptions))) {
        setError(state, "could not subscribe to callback root", vpiSystem);
        return nullptr;
      }
    }
    // A span that grows under live registrations first publishes any change
    // of the old span to them, so the new snapshot drops no change they have
    // not been sent.
    if (newSpan && root.registrations &&
        !talos_rt_vpi_capture_change_unlocked(state->context, root.offset)) {
      setError(state, "callback root state is unavailable");
      return nullptr;
    }
    if (newSpan && !snapshotValueChangeSpan(state, root, target.object,
                                            spanStart, spanEnd)) {
      setError(state, "callback root state is unavailable");
      return nullptr;
    }
    rollback.id = state->valueChanges.add(root.offset, std::move(record));
    if (!rollback.id) {
      setError(state, "callback registration identity space exhausted",
               vpiSystem);
      return nullptr;
    }
    ++root.registrations;
    rollback.counted = true;
    auto *stored = state->valueChanges.find(rollback.id);
    stored->callback.id = rollback.id;
    auto result = makeValueChangeCallbackHandle(state, rollback.id);
    if (!result)
      return nullptr;
    rollback.token = stored->publicToken = reinterpret_cast<uintptr_t>(result);
    const bool handsOff = observedRun && root.registrations == 1 &&
                          state->phase == VPIPhase::Running &&
                          !callbackAtRegionBoundary(state);
    if (handsOff) {
      if (state->watchHandoffTime != state->context->schedulerTime) {
        state->watchHandoffRoots.clear();
        if (state->context->vpiNBACapture & kVPINBACapturePending)
          clearVPINBACaptureUnlocked(state->context);
      }
      state->watchHandoffRoots.reserve(state->watchHandoffRoots.size() + 1);
    }
    if (observedRun && root.registrations == 1) {
      std::vector<uint32_t> roots, actors;
      auto status = talos_rt_observe_writers_unlocked(
          state->context, root.offset, root.width, target.isNet, roots, actors);
      if (status != TALOS_RT_OK) {
        setError(state,
                 "value-change callback has no scoped publishing writer");
        return nullptr;
      }
      root.ownerChecksAtAttach =
          state->context->observedWriters->nativeOwnerChecks;
      root.watchedRoots = std::move(roots);
      root.watchedActors = std::move(actors);
      root.resolvedNet = target.isNet;
      // From now on the writers publish each change, but an update that
      // generated code beneath this registration staged before it commits
      // through the coordinator's publishing barrier
      // (VPIState::watchHandoffRoots).
      if (handsOff) {
        auto *context = state->context;
        const uint64_t now = context->schedulerTime;
        state->watchHandoffRoots.push_back(root.offset);
        state->watchHandoffTime = now;
        context->vpiNBACapture |= kVPINBACapturePending;
        context->vpiNBACaptureTime = now;
        context->vpiNBAHandoffRoot = nbaHandoffRoot;
        // A coordinator running beneath with a word that passes its NBA cut
        // (a generated loop's step, a single step) asks there instead.
        armCaptureYieldWordUnlocked(context);
      }
    }
    rollback.demand = true;
    acquireObservationDemand(state, cbValueChange);
    rollback.committed = true;
    return result;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "value-change callback registry is out of memory",
             vpiSystem);
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not register value-change callback", vpiInternal);
  }
  return nullptr;
}

PLI_INT32 removeValueChangeCallback(VPIState *state, __vpiHandle *handle) {
  ContextMutexLock lock(state->context);
  const auto id = handle->cursor.offset;
  auto *record = state->valueChanges.find(id);
  if (!record) {
    setError(state, "VPI callback was already removed");
    state->handles.recycleCallback(handle->token);
    return 0;
  }
  const uintptr_t primary = record->publicToken;
  auto found = state->valueChangeRoots.find(record->target.rootStateOffset);
  if (found == state->valueChangeRoots.end() || !found->second ||
      !found->second->registrations) {
    setError(state, "callback root ownership is invalid", vpiInternal);
    return 0;
  }
  // Reclaim iterator handles even when the application correctly avoids
  // releasing them after removal made them invalid (LRM 38.38-38.39).
  for (uintptr_t alias : record->aliasTokens)
    state->handles.recycleCallback(alias);
  state->valueChanges.remove(id);
  auto &root = *found->second;
  if (!--root.registrations) {
    resetValueChangeSpan(root);
    talos_rt_unregister_signal_wait_unlocked(state->context,
                                             root.subscriptions);
    if (!root.watchedRoots.empty()) {
      if (state->context->signalDiagnosticsReport)
        std::fprintf(
            stderr,
            "talos-vpi-watch writers=%zu actors=%zu native_owner_checks=%llu\n",
            root.watchedActors.size(),
            state->context->nativeScheduleActors.size(),
            static_cast<unsigned long long>(
                state->context->observedWriters->nativeOwnerChecks -
                root.ownerChecksAtAttach));
      talos_rt_unobserve_writers_unlocked(
          state->context, root.resolvedNet, root.watchedRoots, root.watchedActors);
    }
  }
  state->handles.recycleCallback(primary);
  releaseObservationDemand(state, cbValueChange);
  return 1;
}

// Bits [offset, offset + width) of a plane into out[0, (width + 63) / 64),
// from bit 0 of the result.
void extractValueChangeWindow(const uint64_t *plane, uint64_t offset,
                              uint64_t width, uint64_t *out) {
  const size_t count = (width + 63) / 64;
  for (size_t limb = 0; limb != count; ++limb) {
    const uint64_t bit = offset + limb * 64;
    const unsigned shift = bit % 64;
    const uint64_t bits = std::min<uint64_t>(64, width - limb * 64);
    uint64_t part = plane[bit / 64] >> shift;
    if (shift && bits > 64 - shift)
      part |= plane[bit / 64 + 1] << (64 - shift);
    out[limb] = bits == 64 ? part : part & ((uint64_t{1} << bits) - 1);
  }
}

// Callback payload of a selection wider than 64 bits. Owned by one callback
// invocation, so VPI calls the callback makes cannot invalidate it. The
// results match vpi_get_value on the same object and format.
struct WideCallbackValue {
  std::vector<uint64_t> value, unknown;
  std::vector<s_vpi_vecval> vector;
  std::string string;
  s_vpi_time time{};

  bool format(s_vpi_value &out, uint64_t width, bool isSigned) {
    switch (out.format) {
    case vpiSuppressVal:
      return true;
    case vpiVectorVal: {
      vector.resize((width + 31) / 32);
      for (size_t word = 0; word != vector.size(); ++word) {
        uint32_t a = 0, b = 0;
        for (unsigned bit = 0; bit != 32; ++bit) {
          const uint64_t absolute = word * 32 + bit;
          if (absolute >= width)
            break;
          const bool v = logicBit(value, absolute);
          const bool u = logicBit(unknown, absolute);
          a |= static_cast<uint32_t>(v != u) << bit;
          b |= static_cast<uint32_t>(u) << bit;
        }
        vector[word] = {a, b};
      }
      out.value.vector = vector.data();
      return true;
    }
    case vpiIntVal:
      out.value.integer =
          static_cast<PLI_INT32>(static_cast<uint32_t>(value[0] & ~unknown[0]));
      return true;
    case vpiScalarVal: {
      const bool v = logicBit(value, 0), u = logicBit(unknown, 0);
      out.value.scalar = !u ? (v ? vpi1 : vpi0) : (v ? vpiZ : vpiX);
      return true;
    }
    case vpiRealVal:
      out.value.real =
          static_cast<double>(logicToReal(value, unknown, width, isSigned));
      return true;
    case vpiBinStrVal:
    case vpiOctStrVal:
    case vpiHexStrVal:
      if (!formatRadixValue(string, value, unknown, width,
                            out.format == vpiBinStrVal   ? 1
                            : out.format == vpiOctStrVal ? 3
                                                         : 4))
        return false;
      out.value.str = string.data();
      return true;
    case vpiDecStrVal:
      formatDecimalValue(string, value, unknown, width, isSigned);
      out.value.str = string.data();
      return true;
    case vpiStringVal: {
      const size_t bytes = (width + 7) / 8;
      string.assign(bytes, '\0');
      for (size_t byte = 0; byte != bytes; ++byte) {
        uint8_t character = 0;
        for (unsigned bit = 0; bit != 8; ++bit) {
          const uint64_t absolute = byte * 8 + bit;
          if (absolute < width && logicBit(value, absolute) &&
              !logicBit(unknown, absolute))
            character |= uint8_t{1} << bit;
        }
        string[bytes - 1 - byte] =
            character == 0 ? ' ' : static_cast<char>(character);
      }
      out.value.str = string.data();
      return true;
    }
    case vpiTimeVal: {
      const uint64_t integral = value[0] & ~unknown[0];
      time = {};
      time.type = vpiSimTime;
      time.high = static_cast<PLI_UINT32>(integral >> 32);
      time.low = static_cast<PLI_UINT32>(integral);
      out.value.time = &time;
      return true;
    }
    default:
      return false;
    }
  }
};

bool deliverValueChanges(VPIState *state, bool applicationReturned) {
  if (!state || state != currentState())
    return true;
  state->valueChangeFencePending = false;
  auto *context = state->context;
  if (state->callDepth || state->callbackDepth || context->observerDepth ||
      (!applicationReturned && activeDpiCall))
    return true;
  TALOS_RT_TRY {
    state->valueChanges.drain(
        [&](uint64_t, VPIValueChangeRegistration &record,
            const talos::runtime::VPIPackedChangePublication &event) {
          if (context->schedulerStatus != TALOS_RT_OK ||
              context->destroyPending ||
              talos_rt_v1_scheduler_termination_requested(context))
            return;
          // The publication covers the root's span as it stood when the
          // change was captured. This record was registered before that
          // capture (the queue visits only the registration frontier
          // captured with the publication), and registering widens the span
          // to include the record's range before the record exists; the span
          // only grows while any registration is live, and a reset needs
          // every registration gone, so no record that is visited can
          // predate a reset that its publication follows. So the record's
          // range lies in [base, base + width); the check is defensive.
          const uint64_t selected =
              record.target.selectedOffset - record.target.rootStateOffset;
          if (selected < event.base)
            return;
          const unsigned offset = static_cast<unsigned>(selected - event.base);
          const unsigned width = record.target.selectedWidth;
          if (!event.changes(offset, width))
            return;
          const auto callback = record.callback;
          s_vpi_time time{};
          time.type = callback.time.type;
          if (time.type == vpiSimTime) {
            time.high = static_cast<PLI_UINT32>(event.time >> 32);
            time.low = static_cast<PLI_UINT32>(event.time);
          } else if (time.type == vpiScaledRealTime) {
            time.real = static_cast<double>(event.time / callback.ticksPerUnit);
          }
          talos::runtime::VPIPackedCallbackValue storage;
          // Only a window wider than 64 bits needs heap storage.
          std::optional<WideCallbackValue> wideStorage;
          s_vpi_value value{};
          value.format = record.target.valueFormat;
          bool formatted;
          if (event.width <= 64) {
            formatted = storage.format(value, width, record.target.isSigned,
                                       event.newValue >> offset,
                                       event.newUnknown >> offset);
          } else if (width <= 64) {
            uint64_t windowValue = 0, windowUnknown = 0;
            extractValueChangeWindow(event.newValueWords(), offset, width,
                                     &windowValue);
            extractValueChangeWindow(event.newUnknownWords(), offset, width,
                                     &windowUnknown);
            formatted = storage.format(value, width, record.target.isSigned,
                                       windowValue, windowUnknown);
          } else {
            wideStorage.emplace();
            const size_t count = (width + 63) / 64;
            wideStorage->value.resize(count);
            wideStorage->unknown.resize(count);
            extractValueChangeWindow(event.newValueWords(), offset, width,
                                     wideStorage->value.data());
            extractValueChangeWindow(event.newUnknownWords(), offset, width,
                                     wideStorage->unknown.data());
            formatted =
                wideStorage->format(value, width, record.target.isSigned);
          }
          if (!formatted) {
            context->schedulerStatus = TALOS_RT_INVALID_ARGUMENT;
            return;
          }
          s_cb_data invocation{};
          invocation.reason = cbValueChange;
          invocation.cb_rtn = callback.routine;
          invocation.obj = valueChangeObject(state, *record.binding);
          invocation.time = time.type == vpiSuppressTime ? nullptr : &time;
          invocation.value = value.format == vpiSuppressVal ? nullptr : &value;
          invocation.index = callback.index;
          invocation.user_data = callback.userData;
          if (!invocation.obj) {
            context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
            return;
          }
          ++state->callbackDepth;
          const bool previousCallback = context->vpiTimeCallbackActive;
          context->vpiTimeCallbackActive = true;
          {
            ManagedRunHoldPause pause;
            ApplicationCallback running(state);
            TALOS_RT_TRY { (void)callback.routine(&invocation); }
            TALOS_RT_CATCH_ALL {
              setError(state, "VPI callback raised an exception", vpiInternal);
              context->schedulerStatus = TALOS_RT_FATAL;
            }
          }
          context->vpiTimeCallbackActive = previousCallback;
          runPendingReset(state);
          --state->callbackDepth;
        });
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "value-change callback delivery is out of memory",
             vpiSystem);
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "value-change callback delivery failed", vpiInternal);
    context->schedulerStatus = TALOS_RT_FATAL;
  }
  refreshCallbackIngress(state);
  refreshTimeCallbackDeadline(state);
  return context->schedulerStatus == TALOS_RT_OK;
}

void shutdownValueChangeCallbacks(VPIState *state) {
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
} // namespace

extern "C" talos_rt_status
talos_rt_v1_vpi_capture_nba_commit(talos_rt_context *context, uint32_t last) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!(context->vpiNBACapture & kVPINBACapturePending) || !state ||
      state->watchHandoffTime != context->schedulerTime)
    return TALOS_RT_OK;
  for (uint64_t alias : state->watchHandoffRoots) {
    auto found = state->valueChangeRoots.find(alias);
    if (found == state->valueChangeRoots.end() || !found->second)
      continue;
    // The barrier stored the update in the generated planes; a runtime copy
    // of its own takes it from there before the comparison.
    const auto &root = *found->second;
    refreshCleanRootsFromGeneratedPlanesUnlocked(
        context, root.offset + root.spanStart, root.spanEnd - root.spanStart);
    if (!talos_rt_vpi_capture_change_unlocked(context, alias))
      return context->schedulerStatus;
  }
  if (last) {
    // The staging that preceded the watches has committed.
    state->watchHandoffRoots.clear();
    clearVPINBACaptureUnlocked(context);
  }
  return TALOS_RT_OK;
}

bool talos_rt_vpi_capture_change_unlocked(talos_rt_context *context,
                                          uint64_t alias) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || state != currentState()) {
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
    return false;
  }
  auto found = state->valueChangeRoots.find(alias);
  if (found == state->valueChangeRoots.end() || !found->second ||
      !found->second->registrations)
    return true;
  auto &root = *found->second;
  uint64_t value = 0, unknown = 0;
  const uint64_t spanWidth = root.spanEnd - root.spanStart;
  const uint64_t spanOffset = root.offset + root.spanStart;
  const bool wide = spanWidth > 64;
  const size_t count = (spanWidth + 63) / 64;
  if (wide) {
    if (root.wide.size() != 4 * count ||
        !readWideValueChangeSpan(state, spanOffset, spanWidth,
                                 root.wide.data() + 2 * count,
                                 root.wide.data() + 3 * count)) {
      context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
      return false;
    }
    if (std::equal(root.wide.begin(), root.wide.begin() + 2 * count,
                   root.wide.begin() + 2 * count))
      return true;
  } else {
    if (!readValueChangeSpan(state, spanOffset, spanWidth, value, unknown)) {
      context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
      return false;
    }
    if (value == root.value && unknown == root.unknown)
      return true;
  }
  TALOS_RT_TRY {
    talos::runtime::VPIPackedChangePublication publication{
        alias,
        root.value,
        root.unknown,
        value,
        unknown,
        context->schedulerTime,
        static_cast<uint32_t>(spanWidth),
        static_cast<uint32_t>(root.spanStart)};
    if (wide)
      publication.words = root.wide.data();
    if (!state->valueChanges.publish(publication)) {
      context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
      return false;
    }
    if (wide)
      std::copy(root.wide.begin() + 2 * count, root.wide.end(),
                root.wide.begin());
    root.value = value;
    root.unknown = unknown;
    refreshCallbackIngress(state);
    context->nextVPITimeCallback = context->schedulerTime;
    if (!state->valueChangeFencePending) {
      // Zero is reserved in the existing observer-fence queue. It is never
      // looked up as a SystemVerilog task or given process identity.
      context->pendingDesignComputedWaiters.push_back(0);
      state->valueChangeFencePending = true;
    }
    return true;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL { context->schedulerStatus = TALOS_RT_FATAL; }
  return false;
}

talos_rt_status
talos_rt_vpi_sync_quiet_change_unlocked(talos_rt_context *context,
                                        uint64_t offset, uint64_t width) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  // The next notifying write compares against the quiet put's new value
  // (lrm-2023.txt:73865–73871,74040–74048). Update only snapshot bits the put
  // covered and leave the delivery queue alone.
  for (const auto &[alias, entry] : state->valueChangeRoots) {
    if (!entry || !entry->registrations)
      continue;
    VPIValueChangeRoot &root = *entry;
    const uint64_t begin = root.offset + root.spanStart;
    const uint64_t end = root.offset + root.spanEnd;
    const uint64_t overlap = std::min(end, offset + width);
    const uint64_t spanWidth = end - begin;
    const size_t limbs = (spanWidth + 63) / 64;
    const bool wide = spanWidth > 64;
    for (uint64_t bit = std::max(begin, offset); bit < overlap;) {
      const size_t word = (bit - begin) / 64;
      const unsigned shift = (bit - begin) % 64;
      const uint64_t count = std::min<uint64_t>(overlap - bit, 64 - shift);
      uint64_t value = 0, unknown = 0;
      if (!readValueChangeSpan(state, bit, count, value, unknown) ||
          (wide && root.wide.size() != 4 * limbs))
        return TALOS_RT_INVALID_HANDLE;
      const uint64_t mask =
          (count == 64 ? UINT64_MAX : (uint64_t{1} << count) - 1) << shift;
      auto &oldValue = wide ? root.wide[word] : root.value;
      auto &oldUnknown = wide ? root.wide[limbs + word] : root.unknown;
      oldValue = (oldValue & ~mask) | (value << shift);
      oldUnknown = (oldUnknown & ~mask) | (unknown << shift);
      bit += count;
    }
  }
  return TALOS_RT_OK;
}

bool talos_rt_vpi_deliver_changes_unlocked(talos_rt_context *context) {
  return deliverValueChanges(static_cast<VPIState *>(context->vpiState), false);
}

bool talos_rt_vpi_client_returned_unlocked(talos_rt_context *context) {
  return deliverValueChanges(static_cast<VPIState *>(context->vpiState), true);
}

talos_rt_status talos_rt_vpi_after_client_return(talos_rt_context *context,
                                                 talos_rt_status status) {
  // VPI runs on the simulation thread: the flag is read before locking.
  if (!static_cast<VPIState *>(context->vpiState)->pendingClientReturn)
    return status;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  if (!talos_rt_vpi_client_returned_unlocked(context) && status == TALOS_RT_OK)
    return context->schedulerStatus;
  return status;
}
