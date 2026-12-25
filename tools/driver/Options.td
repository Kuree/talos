//===- Options.td - Talos compiler driver options ---------*- tablegen -*-===//

include "llvm/Option/OptParser.td"

def Action_Group : OptionGroup<"Actions">;
def Output_Group : OptionGroup<"Output options">;
def Preprocessor_Group : OptionGroup<"Preprocessor options">;
def Compilation_Group : OptionGroup<"Compilation options">;
def Diagnostic_Group : OptionGroup<"Diagnostic options">;
def Internal_Group : OptionGroup<"Internal options">;

def help : Flag<["--"], "help">,
  HelpText<"Display available options">;
def h : Flag<["-"], "h">, Alias<help>, Flags<[HelpHidden]>;
def help_hidden : Flag<["--"], "help-hidden">,
  HelpText<"Display all options, including internal options">;
def version : Flag<["--"], "version">,
  HelpText<"Display the Talos and frontend versions">;

def emit_slang : Flag<["-"], "emit-slang">, Group<Action_Group>,
  HelpText<"Emit elaborated Slang dialect MLIR after SystemVerilog import">;
def emit_bindings : Flag<["-"], "emit-bindings">, Group<Action_Group>,
  HelpText<"Emit deterministic elaborated configuration and bind selections">;
def E : Flag<["-"], "E">, Group<Action_Group>,
  HelpText<"Run only the SystemVerilog preprocessor">;
def preprocess : Flag<["--"], "preprocess">, Alias<E>,
  Flags<[HelpHidden]>;
def dump_tokens : Flag<["-"], "dump-tokens">, Group<Action_Group>,
  Flags<[HelpHidden]>,
  HelpText<"List each token and comment of the unpreprocessed source as "
           "'<byte offset> <byte length> <kind>'">;
def emit_talos : Flag<["-"], "emit-talos">, Group<Action_Group>,
  HelpText<"Emit Talos dialect MLIR">;
def emit_sim : Flag<["-"], "emit-sim">, Group<Action_Group>,
  HelpText<"Emit executable simulation SSA MLIR">;
def schedule_format_EQ : Joined<["--"], "schedule-format=">,
  HelpText<"Schedule inspection format: mlir or json">;
def emit_schedule : Flag<["-"], "emit-schedule">, Group<Action_Group>,
  HelpText<"Emit deterministic compute-graph and event-region diagnostics">;
def c : Flag<["-"], "c">, Group<Action_Group>,
  HelpText<"Emit a relocatable object for the selected target">;
def emit_llvm : Flag<["-"], "emit-llvm">, Group<Action_Group>,
  HelpText<"Emit textual LLVM IR for the selected target. An LLVM bug can move "
           "wide loads past writes in it on AArch64: compile it with "
           "-mllvm -disable-cgp-select2branch">;
def emit_dpi_header : Flag<["--"], "emit-dpi-header">, Group<Action_Group>,
  HelpText<"Emit exact C prototypes for DPI imports and exports">;
def print_resource_dir : Flag<["--"], "print-resource-dir">, Group<Action_Group>,
  HelpText<"Print the Talos resource directory and exit">;
def print_host_c_runtime : Flag<["--"], "print-host-c-runtime">,
  Group<Action_Group>, Flags<[HelpHidden]>,
  HelpText<"Print discovered host C-runtime link inputs and exit">;

def o : JoinedOrSeparate<["-"], "o">, Group<Output_Group>,
  MetaVarName<"<file>">,
  HelpText<"Write output to <file> instead of standard output">;
def mlir_print_debuginfo : Flag<["--"], "mlir-print-debuginfo">,
  Group<Output_Group>,
  HelpText<"Include source locations in emitted MLIR">;
def mlir_timing : Flag<["--"], "mlir-timing">, Group<Output_Group>,
  Flags<[HelpHidden]>,
  HelpText<"Report per-pass execution times for the MLIR pipeline">;
def mlir_verify_each : Flag<["--"], "mlir-verify-each">,
  Group<Diagnostic_Group>, Flags<[HelpHidden]>,
  HelpText<"Verify the imported MLIR, and the MLIR after every internal pass instead of at pipeline boundaries">;
def dump_ir_before_EQ : Joined<["--"], "dump-ir-before=">,
  Group<Diagnostic_Group>, Flags<[HelpHidden]>, MetaVarName<"<pass>">,
  HelpText<"Write the module to --dump-ir-path before the first run of <pass> and exit">;
def dump_ir_after_EQ : Joined<["--"], "dump-ir-after=">,
  Group<Diagnostic_Group>, Flags<[HelpHidden]>, MetaVarName<"<pass>">,
  HelpText<"Write the module to --dump-ir-path after the first run of <pass> and exit">;
def dump_ir_path_EQ : Joined<["--"], "dump-ir-path=">,
  Group<Diagnostic_Group>, Flags<[HelpHidden]>, MetaVarName<"<file>">,
  HelpText<"Destination of --dump-ir-before/--dump-ir-after (.mlirbc for bytecode)">;
def fallback_report_EQ : Joined<["--"], "fallback-report=">,
  Group<Diagnostic_Group>, Flags<[HelpHidden]>, MetaVarName<"<file>">,
  HelpText<"Write one JSON line to <file> for each executor or cohort that leaves the tier-1 path, and why">;
def explain_scheduler : Flag<["--"], "explain-scheduler">,
  Group<Diagnostic_Group>,
  HelpText<"Print what turns off the generated clock scheduler for the whole design: each process and the reason">;
def debug_check_wakeups : Flag<["--"], "debug-check-wakeups">,
  Group<Diagnostic_Group>, Flags<[HelpHidden]>,
  HelpText<"Verify at the end of each time slot that every signal wait has exactly one deliverer and that none lost its wake-up; the generated clock loop then ends each slot in the runtime, so a fault of the loop built without this option can stay hidden. A group of processes close to its size limit can be cut differently with this option. Reports no process that generated code runs too often, such as one that it runs forever within one time slot">;
def debug_native_execution_counts : Flag<["--"], "debug-native-execution-counts">,
  Group<Diagnostic_Group>, Flags<[HelpHidden]>,
  HelpText<"Instrument generated native function entries and print counts at exit">;
def sysroot_EQ : Joined<["--"], "sysroot=">, Group<Output_Group>,
  MetaVarName<"<dir>">,
  HelpText<"Use <dir> for wasm32 C and C++ link inputs">;
def target_EQ : Joined<["--"], "target=">, Group<Output_Group>,
  MetaVarName<"<native|wasm32>">,
  HelpText<"Select the code-generation target">;

def threads_EQ : Joined<["--"], "threads=">, Group<Compilation_Group>,
  MetaVarName<"<count>">,
  HelpText<"Set generated simulator worker-lane count">;
def two_state : Flag<["--"], "two-state">, Group<Compilation_Group>,
  HelpText<"Use two-state integral computation and storage (X/Z and initial values become zero)">;
def upf : JoinedOrSeparate<["--"], "upf">, Group<Compilation_Group>,
  MetaVarName<"<file.upf>">,
  HelpText<"Execute UPF power intent after elaborated Slang IR import">;
def saif_EQ : Joined<["--"], "saif=">, Group<Compilation_Group>,
  MetaVarName<"<output.saif>">,
  HelpText<"Write SAIF activity; TG is estimated against a settled zero-delay reference">;
def saif_input_EQ : Joined<["--"], "saif-input=">, Group<Compilation_Group>,
  MetaVarName<"<forward.saif>">,
  HelpText<"Configure activity mappings or library conditions with forward SAIF">;
def upf_allow_hdl_expressions : Flag<["--"], "upf-allow-hdl-expressions">,
  Group<Compilation_Group>,
  HelpText<"Allow direct HDL references in switch expressions (extension to IEEE 1801 6.22)">;
def upf_assume_powered_inputs : Flag<["--"], "upf-assume-powered-inputs">,
  Group<Compilation_Group>,
  HelpText<"Initialize UPF root inputs FULL_ON instead of standard OFF (compatibility mode)">;
def no_two_state_specialization : Flag<["--"], "no-two-state-specialization">,
  Group<Compilation_Group>,
  HelpText<"Disable inferred two-state analysis, narrowing, and guarded specialization">;
def compile_threads_EQ : Joined<["--"], "compile-threads=">,
  Group<Compilation_Group>, MetaVarName<"<count>">,
  HelpText<"Set MLIR, LLD, and LTO code-generation thread count">;
def thinlto_cache_dir_EQ : Joined<["--"], "thinlto-cache-dir=">,
  Group<Compilation_Group>, MetaVarName<"<dir>">,
  HelpText<"Store reusable native ThinLTO objects in <dir>">;
def vpi_EQ : Joined<["--"], "vpi=">, Group<Compilation_Group>,
  MetaVarName<"<off|read|full>">, Values<"off,read,full">,
  HelpText<"Select VPI capability (optimized native executables elide provably unused read access)">;
def execution_tier_EQ : Joined<["--"], "execution-tier=">,
  Group<Compilation_Group>, MetaVarName<"<native|bytecode>">,
  Values<"native,bytecode">,
  HelpText<"Select generated simulator execution tier (default: native)">;
def bytecode_scope_EQ : Joined<["--"], "bytecode-scope=">,
  Group<Compilation_Group>, MetaVarName<"<required|all>">,
  Values<"required,all">,
  HelpText<"Select retained bytecode bodies (default: required)">;
def native_rank_EQ : Joined<["--"], "native-rank=">, Group<Compilation_Group>,
  MetaVarName<"<heuristic|z3>">, Values<"heuristic,z3">,
  HelpText<"Select native evaluator rank analysis (default: heuristic)">;
def native_scheduler_EQ : Joined<["--"], "native-scheduler=">,
  Group<Compilation_Group>, MetaVarName<"<auto|generic|aot|eval>">,
  Values<"auto,generic,aot,eval">,
  HelpText<"Select native scheduler generation (default: hybrid auto)">;
def static_specialization_EQ : Joined<["--"], "static-specialization=">,
  Group<Compilation_Group>, MetaVarName<"<auto|off|on>">,
  Values<"auto,off,on">,
  HelpText<"Select direct static-state and narrow-NBA specialization (auto: on for native output with the auto, eval or AOT native scheduler; otherwise on at -O2 and above)">;
def nba_queue_EQ : Joined<["--"], "nba-queue=">,
  Group<Compilation_Group>, MetaVarName<"<auto|generic>">,
  Values<"auto,generic">,
  HelpText<"Select NBA delivery. The generic queue retains enqueue order and disables direct clocked NBA stores (default: auto)">;
def clocked_kernels_EQ : Joined<["--"], "clocked-kernels=">,
  Group<Compilation_Group>, MetaVarName<"<off|immediate|deferred>">,
  Values<"off,immediate,deferred">,
  HelpText<"Select clocked kernels with direct NBA stores (default: deferred)">;
def observed_kernels_EQ : Joined<["--"], "observed-kernels=">,
  Group<Compilation_Group>, MetaVarName<"<on|off>">,
  Values<"on,off">,
  HelpText<"Resume each clock edge's Observed waiters, such as concurrent assertions, as one process (default: on)">;
def active_handoffs_EQ : Joined<["--"], "active-handoffs=">,
  Group<Compilation_Group>, MetaVarName<"<eval|runtime>">,
  Values<"eval,runtime">,
  HelpText<"Run compiler-selected Active handoffs between combinational processes in the generated evaluator or in the runtime scheduler (default: eval)">;
def forward_copies_EQ : Joined<["--"], "forward-copies=">,
  Group<Compilation_Group>, MetaVarName<"<on|off|census>">,
  Values<"on,off,census">,
  HelpText<"Substitute single-driver continuous assignments into their readers (default: on)">;
def coverage : Flag<["--"], "coverage">, Group<Compilation_Group>,
  HelpText<"Instrument line, toggle, functional, assertion, and FSM coverage">;
def coverage_EQ : Joined<["--"], "coverage=">, Group<Compilation_Group>,
  MetaVarName<"<line,toggle,functional,assertion,fsm>">,
  HelpText<"Select coverage metric families to instrument">;
def coverage_config_EQ : Joined<["--"], "coverage-config=">,
  Group<Compilation_Group>, MetaVarName<"<file.json>">,
  HelpText<"Apply ordered coverage include and exclusion rules">;
def coverage_prefix_map_EQ : Joined<["--"], "coverage-prefix-map=">,
  Group<Compilation_Group>, MetaVarName<"<from>=<to>">,
  HelpText<"Rewrite source path prefixes in coverage schemas">;
def pulse_reject_percent_EQ : Joined<["--"], "pulse-reject-percent=">,
  Group<Compilation_Group>, MetaVarName<"<0..100>">,
  HelpText<"Set the global Clause 30.7 path-pulse reject percentage">;
def pulse_error_percent_EQ : Joined<["--"], "pulse-error-percent=">,
  Group<Compilation_Group>, MetaVarName<"<0..100>">,
  HelpText<"Set the global Clause 30.7 path-pulse error percentage">;
def pulse_style_EQ : Joined<["--"], "pulse-style=">,
  Group<Compilation_Group>, MetaVarName<"<onevent|ondetect>">,
  Values<"onevent,ondetect">,
  HelpText<"Override specify pulse style globally">;
def cancelled_pulses_EQ : Joined<["--"], "cancelled-pulses=">,
  Group<Compilation_Group>, MetaVarName<"<hide|show>">, Values<"hide,show">,
  HelpText<"Override specify negative-pulse display globally">;
def no_negative_timing_checks : Flag<["--"], "no-negative-timing-checks">,
  Group<Compilation_Group>,
  HelpText<"Disable negative timing-check handling (IEEE 1800-2023 31.9.4)">;
def fno_lto : Flag<["-"], "fno-lto">, Group<Compilation_Group>,
  HelpText<"Disable LTO and link the object runtime archive (default)">;
def flto : Flag<["-"], "flto">, Group<Compilation_Group>,
  HelpText<"Enable LTO above -O0 (ThinLTO for partitioned native designs)">;
def O0 : Flag<["-"], "O0">, Group<Compilation_Group>,
  HelpText<"Disable simulation and LLVM optimization">;
def O1 : Flag<["-"], "O1">, Group<Compilation_Group>,
  HelpText<"Enable conservative optimization">;
def O2 : Flag<["-"], "O2">, Group<Compilation_Group>,
  HelpText<"Enable balanced optimization">;
def O3 : Flag<["-"], "O3">, Group<Compilation_Group>,
  HelpText<"Enable aggressive optimization (default)">;

def I : JoinedOrSeparate<["-"], "I">, Group<Preprocessor_Group>,
  MetaVarName<"<dir>">,
  HelpText<"Add a directory to the include search path">;
def incdir_PLUS : Joined<["+"], "incdir+">, Alias<I>,
  HelpText<"Add '+'-separated directories to the include search path">;
def include_directory : Separate<["--"], "include-directory">, Alias<I>,
  Flags<[HelpHidden]>;
def isystem : JoinedOrSeparate<["-"], "isystem">,
  Group<Preprocessor_Group>, MetaVarName<"<dir>">,
  HelpText<"Add a directory to the system include search path">;
def D : JoinedOrSeparate<["-"], "D">, Group<Preprocessor_Group>,
  MetaVarName<"<macro[=value]>">,
  HelpText<"Define a preprocessor macro that overrides source definitions">;
def define_PLUS : Joined<["+"], "define+">, Alias<D>,
  HelpText<"Define '+'-separated preprocessor macros">;
def U : JoinedOrSeparate<["-"], "U">, Group<Preprocessor_Group>,
  MetaVarName<"<macro>">,
  HelpText<"Undefine a preprocessor macro">;
def max_include_depth_EQ : Joined<["--"], "max-include-depth=">,
  Group<Preprocessor_Group>, MetaVarName<"<depth>">,
  HelpText<"Set the maximum nested include depth">;

def f : Separate<["-"], "f">, Group<Compilation_Group>,
  MetaVarName<"<file>">,
  HelpText<"Read additional compilation arguments from a command file">;
def filelist : Separate<["--"], "filelist">, Alias<f>,
  Flags<[HelpHidden]>;
def y : JoinedOrSeparate<["-"], "y">, Group<Compilation_Group>,
  MetaVarName<"<dir>">,
  HelpText<"Add a directory to the module library search path">;
def Y : JoinedOrSeparate<["-"], "Y">, Group<Compilation_Group>,
  MetaVarName<"<extension>">,
  HelpText<"Add a module library filename extension">;
def libext_PLUS : Joined<["+"], "libext+">, Alias<Y>,
  Flags<[HelpHidden]>;
def v : JoinedOrSeparate<["-"], "v">, Group<Compilation_Group>,
  MetaVarName<"<file>">,
  HelpText<"Add a SystemVerilog library file">;
def l : JoinedOrSeparate<["-"], "l">, Alias<v>, Flags<[HelpHidden]>;
def libmap : JoinedOrSeparate<["--"], "libmap">, Group<Compilation_Group>,
  MetaVarName<"<file>">,
  HelpText<"Read SystemVerilog library declarations from a library map">;
def sv_root : Separate<["-"], "sv_root">, Group<Compilation_Group>,
  MetaVarName<"<dir>">,
  HelpText<"Set the Annex J root for following foreign-library options">;
def sv_lib : Separate<["-"], "sv_lib">, Group<Compilation_Group>,
  MetaVarName<"<path-without-extension>">,
  HelpText<"Link an Annex J DPI shared library">;
def sv_liblist : Separate<["-"], "sv_liblist">, Group<Compilation_Group>,
  MetaVarName<"<bootstrap-file>">,
  HelpText<"Read Annex J DPI shared libraries from a bootstrap file">;
def single_unit : Flag<["--"], "single-unit">, Group<Compilation_Group>,
  HelpText<"Treat all primary sources as one compilation unit">;
def libraries_inherit_macros :
  Flag<["--"], "libraries-inherit-macros">, Group<Compilation_Group>,
  HelpText<"Make library files inherit primary-source macro definitions">;
def top_EQ : Joined<["--"], "top=">, Group<Compilation_Group>,
  MetaVarName<"<module>">,
  HelpText<"Select a top-level module; may be specified more than once">;
def G : JoinedOrSeparate<["-"], "G">, Group<Compilation_Group>,
  MetaVarName<"<name=value>">,
  HelpText<"Override a top-level module parameter">;
def std_EQ : Joined<["--"], "std=">, Group<Compilation_Group>,
  MetaVarName<"<1800-2017|1800-2023>">,
  Values<"1800-2017,1800-2023">,
  HelpText<"Select the SystemVerilog language revision">;
def timescale_EQ : Joined<["--"], "timescale=">, Group<Compilation_Group>,
  MetaVarName<"<base/precision>">,
  HelpText<"Set the default time scale">;
def timing_EQ : Joined<["--"], "timing=">, Group<Compilation_Group>,
  MetaVarName<"<min|typ|max>">,
  Values<"min,typ,max">,
  HelpText<"Select min:typ:max expression values and the $sdf_annotate "
           "TOOL_CONTROL triple member">;
def allow_use_before_declare :
  Flag<["--"], "allow-use-before-declare">, Group<Compilation_Group>,
  HelpText<"Allow declarations to be referenced before they appear">;
def ignore_unknown_modules :
  Flag<["--"], "ignore-unknown-modules">, Group<Compilation_Group>,
  HelpText<"Continue when referenced modules cannot be found">;

def W : Joined<["-"], "W">, Group<Diagnostic_Group>,
  MetaVarName<"<warning>">,
  HelpText<"Configure a frontend warning">;
def error_limit_EQ : Joined<["--"], "error-limit=">,
  Group<Diagnostic_Group>, MetaVarName<"<count>">,
  HelpText<"Stop after this many frontend errors">;
def suppress_warnings_EQ : Joined<["--"], "suppress-warnings=">,
  Group<Diagnostic_Group>, MetaVarName<"<path>">,
  HelpText<"Suppress frontend warnings originating below a path">;

def Xslang : Separate<["-"], "Xslang">, Group<Internal_Group>,
  MetaVarName<"<arg>">, Flags<[HelpHidden]>,
  HelpText<"Pass one argument directly to the slang frontend">;
def _DASH_DASH : Option<["--"], "", KIND_REMAINING_ARGS>,
  Flags<[HelpHidden]>;
