//===- SimulationDialect.td - Executable Talos simulation IR -*- td -*-===//

#ifndef TALOS_DIALECT_SIMULATION_SIMULATIONDIALECT_TD
#define TALOS_DIALECT_SIMULATION_SIMULATIONDIALECT_TD

include "mlir/IR/DialectBase.td"

def TalosSimulationDialect : Dialect {
  let name = "simulation";
  let cppNamespace = "::talos::sim";
  let dependentDialects = ["::talos::schedule::ScheduleDialect", "::mlir::arith::ArithDialect",
                           "::mlir::math::MathDialect",
                           "::talos::runtime::TalosRuntimeDialect",
                           "::talos::cov::CoverageDialect",
                           "::talos::dpi::DPIDialect",
                           "::talos::native::NativeDialect"];
  let summary = "Target-independent executable SystemVerilog simulation IR";
  let description = [{
    `simulation` represents executable SystemVerilog after semantic lowering.
    A `simulation.design` owns flattened declarations, reflection metadata,
    and isolated SSA code units. Numeric descriptors identify design storage,
    nets, drivers, events, and processes; symbol references connect code units,
    class declarations, and other retained semantic inventories.

    Packed builtin integers are exact two-state values and
    `!simulation.logic<W>` values carry exact value and unknown planes.
    Operations preserve four-state symbols unless
    their contract explicitly performs truth evaluation, conversion to a
    two-state result, or dynamic-selection fallback. Dynamic selections accept
    integer and four-state indices: an unknown index reads as X in the logic
    domain and zero in the bits domain, and suppresses writes and drives.
    Partially out-of-range selections preserve or update valid positions while
    reads fill invalid positions with X or zero according to the result domain
    and writes ignore invalid positions. Fixed unpacked-array selections use
    the preserved declared range; an invalid index reads the recursive element
    default and suppresses writes.

    Memory effects distinguish storage, heap, scheduler, process, and external
    services. Suspension terminators name continuation blocks and forward the
    values that must survive a wait. Scheduling plans and native scheduler
    actions are represented in the `schedule` dialect; runtime ABI services
    are represented in the `runtime` dialect.
  }];
  let useDefaultAttributePrinterParser = 1;
  let useDefaultTypePrinterParser = 1;
  let hasConstantMaterializer = 1;
  let hasCanonicalizer = 1;
  let hasOperationAttrVerify = 1;
  let hasRegionArgAttrVerify = 1;
  let discardableAttrs = (ins
    // The source subscript of an associative array read, shared by all
    // elaborated copies of that subscript (7.8.6).
    "::mlir::IntegerAttr":$assoc_read_site,
    // Integer range certificates: per function argument, per call or
    // function result (a `#simulation.integer_range` or unit), and symbolic
    // return summaries (a `#simulation.integer_expression` or unit).
    "::talos::sim::IntegerRangeAttr":$integer_range,
    "::mlir::ArrayAttr":$result_ranges,
    "::mlir::ArrayAttr":$result_exprs,
    // Transient no-X/Z certificate for one semantic logic result.
    "::mlir::UnitAttr":$known_logic_result,
    // Module: compiled code roots managed values only at GC polls and at
    // calls that may reach one.
    "::mlir::UnitAttr":$gc_polled,
    // Module: event-time state snapshots require publication barriers before
    // optimization (IEEE 1801 6.50). Retain after UPF intent is erased.
    "::mlir::UnitAttr":$snapshot_publications,
    // Storage/net: each committed transition is externally observed (SAIF).
    "::mlir::UnitAttr":$transition_observable,
    // Function: the inliner's cached callee-invariant `InlineLegality`.
    "::mlir::IntegerAttr":$inline_legality,
    // Module: driver pulse controls for path delays (IEEE 1800 30.7).
    "::mlir::IntegerAttr":$pulse_reject_percent,
    "::mlir::IntegerAttr":$pulse_error_percent,
    "::mlir::BoolAttr":$pulse_on_detect,
    "::mlir::BoolAttr":$pulse_show_cancelled,
    // Module: driver option turning negative timing checks off (IEEE 1800
    // 31.9.4).
    "::mlir::UnitAttr":$no_negative_timing_checks,
    // Constrained randomization (IEEE 1800 18): class metadata and the
    // randomize(), rand_mode() and constraint_mode() protocols between
    // preparation and unit lowering, and constraint-tree annotations.
    "::mlir::UnitAttr":$constraint_mode,
    "::mlir::IntegerAttr":$constraint_mode_block,
    "::mlir::FlatSymbolRefAttr":$constraint_mode_field,
    "::mlir::IntegerAttr":$constraint_mode_static_storage,
    "::mlir::DenseI64ArrayAttr":$constraint_mode_static_storages,
    // Class symbols, most derived first.
    "::mlir::ArrayAttr":$object_random_dispatch_classes,
    "::mlir::UnitAttr":$rand_mode,
    "::mlir::IntegerAttr":$rand_mode_ancestor_mask,
    "::mlir::FlatSymbolRefAttr":$rand_mode_array_field,
    "::mlir::IntegerAttr":$rand_mode_array_storage,
    "::mlir::TypeAttr":$rand_mode_array_type,
    "::mlir::IntegerAttr":$rand_mode_family_mask,
    "::mlir::IntegerAttr":$rand_mode_property,
    "::mlir::IntegerAttr":$rand_mode_selection_mask,
    // `#simulation.rand_mode_dispatch` entries.
    "::mlir::ArrayAttr":$rand_mode_static_dispatch,
    "::mlir::IntegerAttr":$rand_mode_static_storage,
    "::mlir::IntegerAttr":$rand_mode_struct_depth,
    // `#simulation.random_element_modes` entries.
    "::mlir::ArrayAttr":$rand_mode_struct_element_fields,
    // A one-bit and or or in the value and unknown planes of a logical operator.
    // One operand can decide it although evaluating the other is an error.
    "::mlir::UnitAttr":$random_arithmetic_logical,
    "::mlir::UnitAttr":$random_arithmetic_node,
    "::mlir::UnitAttr":$random_arithmetic_operand,
    "::mlir::IntegerAttr":$random_arithmetic_plane,
    "::mlir::IntegerAttr":$random_sequence_match,
    // The attributes of the expressions for the objects among which an inside
    // expression looks for the one that its handle names.
    "::mlir::ArrayAttr":$random_object_index,
    // The bit of the position of that object that the expression is, without it
    // whether the handle names one of the objects.
    "::mlir::IntegerAttr":$random_object_index_bit,
    // On a tree of conditional expressions with such bits for conditions: it
    // reads one variable of the object at the position.
    "::mlir::UnitAttr":$random_object_read,
    // The random containers of the randomized object, as class element plans,
    // whose elements the handle of a member access must not name: they are solved one
    // by one, after the constraint that reads the member.
    "::mlir::ArrayAttr":$random_excluded_containers,
    "::mlir::IntegerAttr":$random_array_element_width,
    "::mlir::FlatSymbolRefAttr":$random_array_mode_field,
    "::mlir::IntegerAttr":$random_constraint_block,
    "::mlir::IntegerAttr":$random_constraint_count,
    // `#simulation.random_container` entries.
    "::mlir::ArrayAttr":$random_container_properties,
    // Hidden i64 fields that carry one randc property's permutation state.
    "::mlir::FlatSymbolRefAttr":$random_cycle_key_field,
    "::mlir::FlatSymbolRefAttr":$random_cycle_position_field,
    "::mlir::UnitAttr":$random_evaluation_error,
    "::mlir::IntegerAttr":$random_evaluation_inputs,
    // Bits of a randomize call's effective constraint blocks that no
    // constraint_mode() call in the design can disable, so they are always
    // enabled (IEEE 1800 18.9).
    "::mlir::IntegerAttr":$random_fixed_constraint_modes,
    // Per-property booleans of a randomize call's planned properties that no
    // rand_mode() call in the design can disable, so they are always active
    // (IEEE 1800 18.8).
    "::mlir::DenseBoolArrayAttr":$random_fixed_property_modes,
    "::mlir::IntegerAttr":$random_function_case_condition,
    "::mlir::UnitAttr":$random_function_conditional,
    "::mlir::UnitAttr":$random_function_expression,
    "::mlir::ArrayAttr":$random_function_order,
    "::mlir::UnitAttr":$random_function_state,
    // A validated automatic function evaluated as an opaque state capture.
    "::mlir::UnitAttr":$random_native_function,
    "::mlir::IntegerAttr":$random_guard_inputs,
    "::mlir::FlatSymbolRefAttr":$random_increment_field,
    // Root-class field containing the 64-bit disabled-property mask.
    "::mlir::FlatSymbolRefAttr":$random_mode_field,
    // Stable base-to-derived index of an effective rand/randc class property.
    "::mlir::IntegerAttr":$random_mode_index,
    // `#simulation.random_nested_constraints` entries.
    "::mlir::ArrayAttr":$random_nested_constraint_modes,
    // `#simulation.random_nested_hooks` entries.
    "::mlir::ArrayAttr":$random_nested_hooks,
    "::mlir::TypeAttr":$random_nested_state_concrete_type,
    // The object's element of `random_nested_state_field`, if that is an array.
    "::talos::sim::RandomArrayElementAttr":$random_nested_state_element,
    "::mlir::FlatSymbolRefAttr":$random_nested_state_field,
    // `#simulation.random_object_step` entries without mode indices.
    "::mlir::ArrayAttr":$random_nested_state_path,
    "::mlir::TypeAttr":$random_nested_state_storage_type,
    // Marks a non-static rand class-handle field as a recursive object edge.
    "::mlir::UnitAttr":$random_object_edge,
    "::talos::sim::RandomizeHookAttr":$random_post_hook,
    "::talos::sim::RandomizeHookAttr":$random_pre_hook,
    "::mlir::IntegerAttr":$random_priority_arguments,
    // Stable conditional/logical expression identity, preserved by expansion.
    "::mlir::IntegerAttr":$random_priority_condition,
    // Parent/condition/polarity contexts for conditional source paths.
    "::mlir::ArrayAttr":$random_priority_contexts,
    "::mlir::IntegerAttr":$random_priority_inputs,
    // Per-atom path masks, argument roles, and branch context indices.
    "::mlir::ArrayAttr":$random_priority_paths,
    // `#simulation.random_property` entries.
    "::mlir::ArrayAttr":$random_properties,
    "::mlir::UnitAttr":$random_real_finite,
    "::mlir::IntegerAttr":$random_receiver_index,
    // `#simulation.random_alias_guard` entries.
    "::mlir::ArrayAttr":$random_recursive_alias_guards,
    "::mlir::FlatSymbolRefAttr":$random_state_field,
    // `#simulation.random_struct_member` entries of a structure property.
    "::mlir::ArrayAttr":$random_struct_members,
    "::mlir::IntegerAttr":$random_total_width,
    "::mlir::IntegerAttr":$random_variable,
    "::mlir::IntegerAttr":$random_variable_bit_offset,
    // Typed RandomVariableKindAttr on a direct packed instance rand property.
    "::talos::sim::RandomVariableKindAttr":$random_variable_kind,
    // Source signedness of a direct packed random variable.
    "::mlir::BoolAttr":$random_variable_signed,
    "::mlir::UnitAttr":$randomize,
    "::mlir::UnitAttr":$randomize_checker_only,
    "::mlir::FlatSymbolRefAttr":$randomize_constraint_template,
    "::mlir::UnitAttr":$randomize_dispatch,
    "::mlir::UnitAttr":$randomize_explicit_properties,
    "::mlir::FlatSymbolRefAttr":$randomize_helper,
    "::mlir::ArrayAttr":$randomize_helper_captures,
    "::mlir::ArrayAttr":$randomize_helper_read_captures,
    "::mlir::UnitAttr":$randomize_helper_receiver,
    "::mlir::UnitAttr":$randomize_nested_dispatch,
    "::mlir::FlatSymbolRefAttr":$randomize_nested_dispatch_field,
    // `#simulation.random_object_step` entries from the receiver to the
    // dispatched object, and the field symbols and array elements along them.
    "::mlir::ArrayAttr":$randomize_nested_dispatch_path,
    "::mlir::ArrayAttr":$randomize_nested_dispatch_selection_path,
    "::mlir::TypeAttr":$randomize_nested_dispatch_storage_type,
    // `#simulation.random_nested_selection` entries.
    "::mlir::ArrayAttr":$randomize_nested_plans,
    "::mlir::FlatSymbolRefAttr":$randomize_plan_class,
    "::mlir::UnitAttr":$randomize_scope,
    "::mlir::IntegerAttr":$static_constraint_storage,
    "::mlir::IntegerAttr":$static_random_array_mode_storage,
    "::mlir::IntegerAttr":$static_random_mode_storage,

    // Assertions (IEEE 1800 16): concurrent monitor construction and the
    // markers that record it, deferred and procedural assertions, and
    // sampled-value defaults.
    "::mlir::UnitAttr":$assertion_action_controlled,
    "::mlir::UnitAttr":$assertion_vacuity_controlled,
    "::mlir::IntegerAttr":$assertion_control_action,
    "::mlir::IntegerAttr":$assertion_control_action_argument,
    "::mlir::DenseI64ArrayAttr":$assertion_control_assertion_types,
    "::mlir::IntegerAttr":$assertion_control_assertion_types_argument,
    "::mlir::DenseI64ArrayAttr":$assertion_control_depths,
    "::mlir::DenseI64ArrayAttr":$assertion_control_directive_types,
    "::mlir::IntegerAttr":$assertion_control_directive_types_argument,
    "::mlir::DenseI64ArrayAttr":$assertion_control_ids,
    "::mlir::IntegerAttr":$assertion_control_levels_argument,
    "::mlir::IntegerAttr":$assertion_control_target_id,
    "::mlir::UnitAttr":$assertion_controlled,
    "::mlir::UnitAttr":$assertion_kill_controlled,
    "::mlir::ArrayAttr":$assertion_local_types,
    "::mlir::StringAttr":$assertion_path,
    "::mlir::IntegerAttr":$assertion_target_id,
    "::mlir::UnitAttr":$asynchronous_property_abort,
    // Monitor function: one `#simulation.boolean_minimization` per minimized
    // property operand, in lowering order.
    "::mlir::ArrayAttr":$boolean_minimizations,
    "::mlir::IntegerAttr":$bounded_antecedent_horizon,
    "::mlir::IntegerAttr":$branching_antecedent_alternatives,
    "::mlir::UnitAttr":$branching_antecedent_backedge,
    "::mlir::IntegerAttr":$branching_antecedent_channel,
    "::mlir::StringAttr":$branching_antecedent_consequent_eos_strength,
    "::mlir::UnitAttr":$branching_antecedent_consequent_trigger,
    "::mlir::UnitAttr":$branching_antecedent_eos_coalescer,
    "::mlir::UnitAttr":$branching_antecedent_eos_report,
    "::mlir::StringAttr":$branching_antecedent_eos_result,
    "::mlir::IntegerAttr":$branching_antecedent_eos_source_age,
    "::mlir::UnitAttr":$branching_antecedent_existential_failure,
    "::mlir::UnitAttr":$branching_antecedent_existential_success,
    "::mlir::IntegerAttr":$branching_antecedent_match_channels,
    "::mlir::UnitAttr":$branching_antecedent_matched_history,
    "::mlir::UnitAttr":$branching_antecedent_monitor,
    "::mlir::UnitAttr":$branching_antecedent_result_cancel,
    "::mlir::UnitAttr":$branching_antecedent_result_coalescer,
    "::mlir::IntegerAttr":$branching_antecedent_result_horizon,
    "::mlir::UnitAttr":$branching_antecedent_universal_failure,
    "::mlir::UnitAttr":$branching_antecedent_universal_success,
    "::mlir::UnitAttr":$branching_antecedent_vacuity,
    "::mlir::IntegerAttr":$branching_consequent_alternative,
    "::mlir::UnitAttr":$branching_consequent_alternative_cancel,
    "::mlir::IntegerAttr":$branching_consequent_alternatives,
    "::mlir::UnitAttr":$branching_consequent_backedge,
    "::mlir::UnitAttr":$branching_consequent_eos_coalescer,
    "::mlir::StringAttr":$branching_consequent_intrinsic_eos_strength,
    "::mlir::UnitAttr":$branching_consequent_monitor,
    "::mlir::UnitAttr":$branching_consequent_nonoverlapped,
    "::mlir::UnitAttr":$branching_consequent_trigger,
    "::mlir::IntegerAttr":$branching_sequence_alternatives,
    "::mlir::UnitAttr":$branching_sequence_monitor,
    "::mlir::UnitAttr":$clocking_event_monitor,
    "::mlir::StringAttr":$clocking_event_monitor_path,
    "::mlir::UnitAttr":$combined_boolean_branching_monitor,
    "::mlir::IntegerAttr":$combined_boolean_branching_pairs,
    "::mlir::IntegerAttr":$combined_boolean_branching_pairs_before_minimization,
    "::mlir::UnitAttr":$combined_bounded_branching_monitor,
    "::mlir::IntegerAttr":$combined_bounded_branching_pairs,
    "::mlir::IntegerAttr":$combined_bounded_branching_pairs_before_minimization,
    "::mlir::UnitAttr":$concurrent_abort_counted,
    "::mlir::StringAttr":$concurrent_action_class,
    "::mlir::UnitAttr":$concurrent_action_control,
    "::mlir::UnitAttr":$concurrent_attempt_action_state,
    "::mlir::UnitAttr":$concurrent_attempt_action_state_load,
    "::mlir::IntegerAttr":$concurrent_attempt_action_state_next,
    "::mlir::UnitAttr":$concurrent_attempt_action_state_storage,
    "::mlir::UnitAttr":$concurrent_attempt_action_state_store,
    "::mlir::UnitAttr":$concurrent_attempt_enable,
    "::mlir::UnitAttr":$concurrent_attempt_start,
    "::mlir::UnitAttr":$concurrent_eos_forced_completion,
    "::mlir::UnitAttr":$concurrent_eos_report,
    "::mlir::UnitAttr":$concurrent_eos_vacuous,
    "::mlir::UnitAttr":$concurrent_kill_epoch,
    "::mlir::UnitAttr":$concurrent_kill_epoch_check,
    "::mlir::UnitAttr":$concurrent_kill_epoch_storage,
    "::mlir::UnitAttr":$concurrent_match_call,
    "::mlir::UnitAttr":$concurrent_match_call_chain,
    "::mlir::UnitAttr":$concurrent_match_call_kill_epoch,
    "::mlir::UnitAttr":$concurrent_report_kill_epoch,
    "::mlir::StringAttr":$consequent_end_of_simulation_strength,
    "::mlir::UnitAttr":$consequent_first_match_equivalence,
    "::mlir::UnitAttr":$cover_sequence_per_match,
    // A concurrent assertion outlined as a report that only records its
    // coverage success.
    "::mlir::UnitAttr":$assertion_coverage_report,
    "::mlir::UnitAttr":$default_assertion_failure,
    // Storage of the activation epoch that a process advances at each
    // deferred assertion flush point (IEEE 1800 16.4.2). On a deferred
    // assertion and on the enqueue of its pending report.
    "::mlir::IntegerAttr":$deferred_epoch_storage,
    // On an assignment whose expression a release evaluates again (a continuous
    // assignment, a port connection or a procedural assign): the storage of its
    // own counter, for which it waits (IEEE 1800-2023 10.6.2).
    "::mlir::IntegerAttr":$release_epoch_storage,
    // Where a procedural assign or a deassign names a variable: the storage
    // that holds the ID of the counter of the active assign, or 0.
    "::mlir::IntegerAttr":$release_owner_storage,
    // On a variable and where a release names it: the parts that assignments
    // drive, as the five fields of a ReleasedPart each.
    "::mlir::DenseI64ArrayAttr":$released_parts,
    // On a block that a disable names and on that disable: the storage that
    // the disable advances to clear the pending procedural concurrent
    // assertions of the block (IEEE 1800-2023 16.14.6.4).
    "::mlir::IntegerAttr":$assertion_epoch_storage,
    // A unique, unique0 or priority check in a subroutine that $strobe or
    // $monitor arguments call, whose violation is reported when detected.
    "::mlir::UnitAttr":$immediate_violation_report,
    // On the observer of a wait statement's condition that writes nothing,
    // whatever it calls, and controls no process: the process evaluates it when
    // it runs.
    "::mlir::UnitAttr":$observer_reads_only,
    // On a net whose strengths change only with its value (IEEE 1800-2023
    // 21.2.1.4).
    "::mlir::UnitAttr":$value_sets_strength,
    // A wait statement in a design with deferred reports: its end flushes the
    // ones on the queue of its process (IEEE 1800-2023 16.4.2).
    "::mlir::UnitAttr":$flushes_deferred_reports,
    "::mlir::UnitAttr":$deferred_evaluator,
    "::mlir::BoolAttr":$deferred_result,
    "::mlir::UnitAttr":$empty_antecedent_nonoverlap,
    "::mlir::StringAttr":$end_of_simulation_strength,
    "::mlir::IntegerAttr":$expect_bounded_alternatives,
    "::mlir::UnitAttr":$expect_bounded_branching,
    "::mlir::IntegerAttr":$expect_bounded_horizon,
    "::mlir::IntegerAttr":$expect_bounded_state_words,
    "::mlir::StringAttr":$expect_done_path,
    "::mlir::UnitAttr":$expect_eos_coordinator,
    "::mlir::UnitAttr":$expect_monitor,
    "::mlir::UnitAttr":$expect_monitor_actor,
    "::mlir::IntegerAttr":$expect_one_cycle_alternatives,
    "::mlir::UnitAttr":$expect_one_cycle_branching,
    "::mlir::StringAttr":$expect_operand_strength,
    "::mlir::StringAttr":$expect_result_path,
    "::mlir::UnitAttr":$first_match_monitor,
    "::mlir::UnitAttr":$first_match_priority,
    "::mlir::IntegerAttr":$first_match_priority_groups,
    "::mlir::UnitAttr":$followed_by_monitor,
    "::mlir::UnitAttr":$global_future_monitor,
    "::mlir::UnitAttr":$global_future_resolver,
    "::mlir::UnitAttr":$global_future_wait,
    "::mlir::UnitAttr":$implication_antecedent,
    "::mlir::UnitAttr":$implication_antecedent_failure,
    // The number of the sequence method matched use (IEEE 1800-2023 16.13.5)
    // that a call, or one of the two processes recording its end points and
    // clock ticks, belongs to.
    "::mlir::IntegerAttr":$matched_tracker,
    "::mlir::IntegerAttr":$mixed_empty_antecedent_current_tick_channels,
    "::mlir::IntegerAttr":$mixed_empty_antecedent_handoff_channels,
    "::mlir::UnitAttr":$mixed_empty_antecedent_nonoverlap,
    "::mlir::UnitAttr":$monitor_callback,
    "::mlir::UnitAttr":$multiclock_sequence_coordinator,
    "::mlir::UnitAttr":$multiclock_sequence_eos_coordinator,
    "::mlir::StringAttr":$negated_operand_end_of_simulation_strength,
    "::mlir::UnitAttr":$overlapped_empty_matches_ignored,
    "::mlir::UnitAttr":$persistent_antecedent_final_handoff,
    "::mlir::UnitAttr":$persistent_antecedent_handoff,
    "::mlir::IntegerAttr":$persistent_antecedent_handoff_states,
    "::mlir::UnitAttr":$persistent_delay_aggregate_tokens,
    "::mlir::UnitAttr":$persistent_delay_all_matches,
    "::mlir::UnitAttr":$persistent_delay_implication,
    "::mlir::IntegerAttr":$persistent_delay_minimum,
    "::mlir::UnitAttr":$persistent_delay_monitor,
    "::mlir::UnitAttr":$persistent_delay_nonoverlapped,
    "::mlir::IntegerAttr":$persistent_delay_prefix_horizon,
    "::mlir::UnitAttr":$persistent_first_match_equivalence,
    "::mlir::UnitAttr":$persistent_implication_activation,
    "::mlir::UnitAttr":$persistent_implication_antecedent_result,
    "::mlir::UnitAttr":$persistent_implication_handoff,
    "::mlir::UnitAttr":$persistent_monitor,
    // A spawn that starts a $strobe or $fstrobe display in the Postponed
    // region (IEEE 1800-2023 21.2.2): fire-and-forget, a cold runtime leaf of
    // the spawning activation.
    "::mlir::UnitAttr":$postponed_display,
    // A net or storage whose continuous copy was forwarded into its readers
    // while a waveform dump may name it (IEEE 1800-2023 21.7): its value at the
    // end of every time slot is the bits [low, low + width) of the source root
    // [is_net, source_id, low]. The design database points its name there.
    "::mlir::DenseI64ArrayAttr":$waveform_source,
    // A retained storage copy whose settled bits equal another storage view.
    // Only Postponed VCD collection uses [source_id, low]; VPI addresses
    // the original declaration and observes its actual publication time.
    "::mlir::DenseI64ArrayAttr":$postponed_waveform_alias,
    "::mlir::UnitAttr":$persistent_repetition_all_matches,
    "::mlir::UnitAttr":$persistent_repetition_antecedent,
    "::mlir::UnitAttr":$persistent_repetition_dfa,
    "::mlir::UnitAttr":$persistent_repetition_implication,
    "::mlir::StringAttr":$persistent_repetition_kind,
    "::mlir::IntegerAttr":$persistent_repetition_max,
    "::mlir::IntegerAttr":$persistent_repetition_min,
    "::mlir::UnitAttr":$persistent_repetition_monitor,
    "::mlir::UnitAttr":$persistent_repetition_nonoverlapped,
    "::mlir::IntegerAttr":$persistent_repetition_states,
    "::mlir::UnitAttr":$persistent_repetition_unbounded,
    "::mlir::UnitAttr":$persistent_unary_aggregate_tokens,
    "::mlir::UnitAttr":$persistent_unary_implication,
    "::mlir::StringAttr":$persistent_unary_kind,
    "::mlir::IntegerAttr":$persistent_unary_minimum,
    "::mlir::UnitAttr":$persistent_unary_monitor,
    "::mlir::UnitAttr":$persistent_unary_nonoverlapped,
    "::mlir::UnitAttr":$persistent_until_aggregate_tokens,
    "::mlir::UnitAttr":$persistent_until_implication,
    "::mlir::UnitAttr":$persistent_until_inclusive,
    "::mlir::StringAttr":$persistent_until_kind,
    "::mlir::UnitAttr":$persistent_until_monitor,
    "::mlir::UnitAttr":$persistent_until_nonoverlapped,
    "::mlir::UnitAttr":$persistent_until_strong,
    "::mlir::UnitAttr":$procedural_assertion_attempt,
    "::mlir::StringAttr":$procedural_assertion_epoch_reference,
    "::mlir::StringAttr":$procedural_assertion_epoch_value,
    "::mlir::StringAttr":$property_abort_action,
    // On a name in the argument of a sampled value function: an iterator or an
    // automatic variable, whose sampled value is its current value, or a static
    // variable with an initializer, whose default sampled value is the value
    // from its declaration (IEEE 1800-2023 16.5.1).
    "::mlir::UnitAttr":$sample_default_current,
    "::mlir::UnitAttr":$sample_default_declared,
    "::mlir::UnitAttr":$sequence_endpoint_default_clock,
    "::mlir::UnitAttr":$sequence_endpoint_event,
    "::mlir::UnitAttr":$sequence_endpoint_monitor,
    "::mlir::StringAttr":$sequence_endpoint_path,
    "::mlir::UnitAttr":$strong_weak_monitor,
    "::mlir::StringAttr":$sva_transition_normal_form,
    "::mlir::UnitAttr":$synchronous_property_abort,
    "::mlir::UnitAttr":$temporal_property_negation,
    "::mlir::UnitAttr":$temporal_property_negation_outside_abort,
    "::mlir::IntegerAttr":$vacuous_sequence_alternatives,

    // Storage declaration: the bits, as sorted (offset, width) pairs within
    // the root, expected to hold X/Z once the design runs
    // (SteadyUnknownAnalysis). A guess: schedule.known.roots holds only
    // while the root's unknown plane matches it exactly.
    "::mlir::DenseI64ArrayAttr":$steady_unknown,
    // Driver declaration: the driver is the lone strong contribution to every
    // bit it drives, on a wire nothing can force or release, and every drive
    // of it resolves at once (ContributionMirrorAnalysis). Its slot always
    // equals those net bits, so readers may take them from the net and native
    // drives need not store it. Set before bytecode is encoded.
    "::mlir::UnitAttr":$contribution_mirrors_net,

    // Timing, specify paths, nets and UDPs (IEEE 1800 28-32).
    "::mlir::UnitAttr":$continuous_store,
    // Compiler-generated power-state transition process. Its corruption
    // writes affect scheduling/dataflow, but are not HDL assignment drivers.
    "::mlir::UnitAttr":$power_monitor,
    // Immutable code-unit provenance: an input connection computes an actual
    // expression rather than routing an addressable object. UPF needs its
    // parent scope even after port projection/inlining removes the function
    // (IEEE 1801 6.20 and 9.5.3).
    "::mlir::UnitAttr":$computed_port_input,
    // Time scaling preparation freezes onto each code unit for unit lowering;
    // finalization removes it with the unit's bindings.
    "::mlir::IntegerAttr":$delay_quantum,
    "::mlir::IntegerAttr":$delay_scale,
    "::mlir::UnitAttr":$delayed_net,
    "::mlir::UnitAttr":$initial_driver_x,
    // Private value storage backing an input wire starts undriven (Z).
    "::mlir::UnitAttr":$initially_undriven,
    // A 2-state integer storage's value in the initial state image, in place
    // of zero. The image is in place before VPI starts and before any process
    // runs; a VPI delay cell starts at its object's compiled delay.
    "::mlir::IntegerAttr":$initial_value,
    // A fixed unpacked `interconnect` can acquire a distinct data/net type for
    // every leaf (IEEE 1800 6.6.8). Prepare represents those typeless
    // structural aggregates as independent typed descriptors and freezes the
    // selected descriptor path directly on each semantic leaf expression.
    "::mlir::StringAttr":$interconnect_leaf_path,
    // `#simulation.interconnect_leaf` entries.
    "::mlir::ArrayAttr":$interconnect_leaves,
    "::mlir::SymbolRefAttr":$interconnect_nettype,
    "::talos::sim::VPITypeSemanticsAttr":$interconnect_vpi_type,
    "::mlir::DenseI64ArrayAttr":$mos_topology_ids,
    // The source of the explicit delayed signal (IEEE 1800-2023 31.9.1) that a
    // compiler-made continuous assignment drives from the source's delayed
    // copy.
    "::mlir::StringAttr":$delayed_signal_source,
    "::mlir::UnitAttr":$negative_timing_adjusted,
    "::mlir::UnitAttr":$negative_timing_delay_commit,
    "::mlir::UnitAttr":$negative_timing_delay_monitor,
    "::mlir::UnitAttr":$vpi_inventory_pruned,
    "::mlir::UnitAttr":$negative_timing_transport_activation,
    "::mlir::DenseI64ArrayAttr":$pass_switch_ids,
    "::mlir::DenseI64ArrayAttr":$propagation_delays,
    "::mlir::BoolAttr":$runtime_propagation_unit_delay,
    "::mlir::BoolAttr":$runtime_charge_decay,
    "::mlir::StringAttr":$resolution_function_path,
    "::mlir::SymbolRefAttr":$resolution_function_symbol,
    "::mlir::UnitAttr":$skew_deadline_helper,
    "::mlir::IntegerAttr":$strength_bank,
    "::mlir::IntegerAttr":$strength_driver_bank,
    "::mlir::IntegerAttr":$strength_group,
    "::mlir::DenseI64ArrayAttr":$timing_adjusted_ticks,
    "::mlir::DenseI64ArrayAttr":$timing_check_arg_ticks,
    "::mlir::UnitAttr":$timing_check_coordinator,
    "::mlir::DenseI64ArrayAttr":$timing_delayed_source_delays,
    "::mlir::DenseI64ArrayAttr":$timing_delayed_storage_ids,
    "::mlir::DenseI64ArrayAttr":$timing_delayed_terminal_indices,
    "::mlir::FlatSymbolRefAttr":$timing_timer_helper,
    "::mlir::IntegerAttr":$timing_timer_storage,
    // The `#simulation.udp` declaration of a primitive instance's unit.
    "::talos::sim::UdpAttr":$udp_metadata,
    "::mlir::UnitAttr":$user_defined_net,
    "::mlir::UnitAttr":$user_net_driver,
    "::mlir::UnitAttr":$user_net_raw_drive,

    // Calls, classes, captures, processes and initializers.
    "::mlir::UnitAttr":$aggregate_member_initializers,
    "::mlir::UnitAttr":$automatic_reference_capture,
    // Transient function attribute containing ArgumentBindingAttr,
    // LocalBindingAttr, and ConstantBindingAttr entries, frozen by preparation
    // for unit lowering and removed by finalization.
    "::mlir::ArrayAttr":$bindings,
    "::mlir::FlatSymbolRefAttr":$callee,
    "::mlir::ArrayAttr":$callee_captures,
    // The read captures whose dynamic arrays the callee may read into.
    "::mlir::ArrayAttr":$callee_container_read_captures,
    "::mlir::ArrayAttr":$callee_method_reads,
    // For each read capture or virtual interface member of which the callee
    // reads only parts, their offsets and widths in turn, as DenseI64ArrayAttr.
    "::mlir::DictionaryAttr":$callee_read_windows,
    // `#simulation.callee_formal` entries, one per callee formal.
    "::mlir::ArrayAttr":$callee_formals,
    // The written captures the callee writes with a nonblocking assignment.
    "::mlir::ArrayAttr":$callee_nonblocking_written_captures,
    // The written captures the callee writes through a select: a part of them,
    // not known here.
    "::mlir::ArrayAttr":$callee_part_written_captures,
    "::mlir::ArrayAttr":$callee_read_captures,
    // The interface members the callee reads through a virtual interface
    // handle, writes in a part not known here, writes whole, and writes with
    // a nonblocking assignment, each named by the interface and member as
    // "interface\nmember".
    "::mlir::ArrayAttr":$callee_virtual_interface_nonblocking_writes,
    "::mlir::ArrayAttr":$callee_virtual_interface_method_writes,
    "::mlir::ArrayAttr":$callee_virtual_interface_part_writes,
    "::mlir::ArrayAttr":$callee_virtual_interface_reads,
    "::mlir::ArrayAttr":$callee_virtual_interface_whole_writes,
    // The written captures some write in the callee is known to cover whole.
    "::mlir::ArrayAttr":$callee_whole_written_captures,
    "::mlir::ArrayAttr":$callee_written_captures,
    "::talos::sim::CaptureKindAttr":$capture_kind,
    // Marks an explicit class-containing bit-stream conversion whose source is
    // exactly the enclosing method's current-instance `this`. This exception is
    // semantic: aliases and handles reached through another expression never
    // inherit it.
    "::mlir::UnitAttr":$class_bitstream_allow_hidden_root,
    "::mlir::IntegerAttr":$class_bitstream_bytecode_function,
    "::mlir::IntegerAttr":$class_bitstream_bytecode_site,
    // Marks an executable class field that corresponds to a source-declared
    // instance property. Compiler-owned fields and static properties are absent
    // from the object bit-stream inventory.
    "::mlir::UnitAttr":$class_bitstream_member,
    // Marks the instance field holding an embedded covergroup's handle. A
    // shallow copy sets it to null in the new object (IEEE 1800 8.12).
    "::mlir::UnitAttr":$embedded_covergroup,
    // Marks a code unit for a checker procedure or continuous assignment
    // (IEEE 1800 17.5, 17.7.3). It runs in Reactive, and a checker
    // always_ff reads sampled values outside its event control.
    "::mlir::UnitAttr":$checker_procedure,
    // Module marker set by preparation when source classes may be bitstreamed;
    // it keeps whole-design class planning off ordinary compilation paths.
    "::mlir::UnitAttr":$class_bitstream_source,
    // Source member visibility retained for recursive class bit-stream
    // legality.
    "::talos::sim::MemberVisibilityAttr":$class_bitstream_visibility,
    "::mlir::IntegerAttr":$class_bitstream_width,
    "::mlir::FlatSymbolRefAttr":$class_field,
    "::mlir::UnitAttr":$class_instance,
    // Exact declaration for a source call or method implementation. On the
    // implementation, the symbol edge survives ordinary-call normalization
    // and keeps its native binding exactly while the method is reachable.
    "::mlir::FlatSymbolRefAttr":$class_method,
    "::mlir::IntegerAttr":$class_signature,
    "::mlir::IntegerAttr":$class_slot,
    "::mlir::UnitAttr":$class_super,
    "::mlir::UnitAttr":$class_virtual,
    "::mlir::StringAttr":$constant_value,
    "::mlir::UnitAttr":$constructor,
    "::mlir::IntegerAttr":$control_target_id,
    "::mlir::UnitAttr":$covergroup_block_event_sample_evaluator,
    "::mlir::UnitAttr":$covergroup_event_sample_evaluator,
    "::mlir::UnitAttr":$covergroup_strobe_sample_evaluator,
    // Marks an event storage cell whose declaration initializer supplies the
    // initial handle. The root initializer must not first create an unused
    // synchronization object for such a cell (IEEE 1800 6.17).
    "::mlir::UnitAttr":$event_explicit_initializer,
    // Marks a foreach iterator that must remain addressable while an outlined
    // observer reevaluates an expression from the loop body.
    "::mlir::UnitAttr":$foreach_iterator_observer_capture,
    "::mlir::IntegerAttr":$fork_code_unit_id,
    "::mlir::FlatSymbolRefAttr":$initialize_field,
    "::mlir::StringAttr":$initialize_net,
    "::mlir::StringAttr":$initialize_static,
    "::mlir::IntegerAttr":$initialize_subelement,
    "::talos::sim::CovergroupInstanceOptionKindAttr":$initialize_type_option_kind,
    // Connect a one-time static option initializer to its typed coverage owner.
    "::mlir::SymbolRefAttr":$initialize_type_option_owner,
    "::mlir::UnitAttr":$is_task,
    "::mlir::UnitAttr":$lowered,
    // On a store that makes what a reference to an element names: the empty
    // container of a variable that has none yet, or the missing entry of an
    // associative array (7.8.7). It has no meaning on a store of another shape
    // (makesReferencedElement).
    "::mlir::UnitAttr":$makes_referenced_element,
    // On a design in which nothing that the compiler can tell changes a
    // variable, net or object in the Postponed region (4.4.2.9). Only
    // talos-sim-private-argument-copies may set it, and only after its check
    // succeeded: later passes trust it and do not check again. IR that comes
    // from elsewhere must not have it.
    "::mlir::UnitAttr":$postponed_checked,
    "::mlir::IntegerAttr":$nba_event_code_unit_id,
    "::mlir::UnitAttr":$nba_event_action,
    // A process that samples a clocking input at the edge that its skew names.
    // It runs before the others of its region, so that a clocking event at that
    // edge finds the sample (IEEE 1800-2023 14.13).
    "::mlir::UnitAttr":$clocking_edge_sampler,
    // Marks a suspension lowered from an implicit event control (@*).
    "::mlir::UnitAttr":$implicit_event_wait,
    // What an always_comb or always_latch process, or a function it calls,
    // writes: a storage descriptor, the first bit and the number of bits for
    // each part, -1 for all bits. Its implicit sensitivity leaves them out
    // (IEEE 1800-2023 9.2.2.2.1).
    "::mlir::DenseI64ArrayAttr":$implicit_writes,
    // A read of a sampled value, or a call, that adds nothing to the implicit
    // sensitivity of always_comb and always_latch, such as one in the action
    // block of an immediate assertion (IEEE 1800-2023 9.2.2.2.1).
    "::mlir::UnitAttr":$no_implicit_sensitivity,
    // The code arming the event evaluates this subtree once and supplies
    // its result to the observer (IEEE 1800-2023 14.15).
    "::mlir::UnitAttr":$clocking_index,
    "::mlir::StringAttr":$nba_event_hierarchy,
    "::mlir::FlatSymbolRefAttr":$observer,
    "::mlir::ArrayAttr":$observer_captures,
    // Optional packed/real result type imposed by the context that requested an
    // observer. Procedural continuous assignments use the target's assignment
    // type so every reevaluation has exactly the same conversion as the initial
    // statement execution.
    "::mlir::TypeAttr":$observer_coerced_type,
    "::mlir::ArrayAttr":$observer_dependencies,
    "::mlir::IntegerAttr":$observer_result,
    "::mlir::UnitAttr":$placeholder,
    // Marks a Simulation-dialect property-initializer fragment deliberately
    // nested in semantic constructor syntax so unit lowering preserves its
    // position immediately after an explicit super.new call.
    "::mlir::UnitAttr":$prepared_initializer,
    "::mlir::UnitAttr":$resumable_control_target,
    // A resumable named block that a disable may target from another process:
    // from outside the block, or from a fork child within it.
    "::mlir::UnitAttr":$external_control_target,
    // A disable whose target is the outermost scope of a procedure. It flushes
    // the procedure's deferred assertion reports; disabling a task or an inner
    // scope does not (IEEE 1800-2023 16.4.4).
    "::mlir::UnitAttr":$outermost_scope_disable,
    // Hierarchical path of the variable that holds a function's return value.
    "::mlir::StringAttr":$return_variable_path,
    // The observer of an event control or wait condition. Its evaluations
    // report the managed values they read, so the waiting process watches the
    // objects its variables hold now (IEEE 1800-2023 9.4.2, 9.4.3).
    "::mlir::UnitAttr":$reports_managed_reads,
    // A call that an event control or wait condition makes. It calls a copy of
    // its callee that reports the managed values it reads, so the condition is
    // evaluated again when one of them changes (IEEE 1800-2023 9.4.2).
    "::mlir::UnitAttr":$reports_callee_reads,
    // A call in the argument of a sampled value function whose result depends
    // only on its arguments and which has no other effect. It can be evaluated
    // on the past values of its arguments (IEEE 1800-2023 16.9.3).
    "::mlir::UnitAttr":$repeatable_call,
    // A call in the argument of a sampled value function other than $sampled.
    // Its function reads sampled values of the static variables and nets
    // outside of it (IEEE 1800-2023 16.9.3).
    "::mlir::UnitAttr":$history_call,
    // The variables and nets that a repeatable history call reads, for an
    // evaluation on their values at an earlier tick.
    "::mlir::ArrayAttr":$sampled_external_reads,
    // A lowered call whose function reads the values from the Preponed region,
    // or the default sampled values. TalosSimMaterializeSampledCalls has it call
    // a copy of the function that does so (IEEE 1800-2023 16.5.1).
    "::mlir::UnitAttr":$reads_sampled_values,
    "::mlir::UnitAttr":$reads_sampled_defaults,
    // A variable that nothing writes after its initialization, so that its
    // sampled value is its value.
    "::mlir::UnitAttr":$never_written,
    // Function stub for a repeatable call evaluated on past values: original
    // callee and bound descriptors.
    "::mlir::FlatSymbolRefAttr":$sampled_call_target,
    "::mlir::ArrayAttr":$sampled_call_reads,
    // A $past gate expression proven true at every tick (IEEE 1800-2023 16.9.3).
    "::mlir::UnitAttr":$always_true_gate,
    // A $past gate expression naming a static variable with a constant true
    // initializer and no SystemVerilog writes, which VPI may still write.
    "::mlir::UnitAttr":$unwritten_true_gate,
    "::mlir::UnitAttr":$sampled_observer,
    "::mlir::UnitAttr":$static_class_property,
    "::mlir::UnitAttr":$static_class_receiver,
    // A call of a built-in pre_randomize() or post_randomize() that no base
    // class declares, which has no effect (IEEE 1800-2023 18.6.2).
    "::mlir::UnitAttr":$empty_randomize_hook,
    "::mlir::UnitAttr":$static_initializer,
    "::mlir::StringAttr":$static_net_constant,
    "::mlir::IntegerAttr":$static_site_id,
    // Marks a storage descriptor that a subroutine owns. Its writers are the
    // subroutine's callers rather than drivers of a design variable.
    "::mlir::UnitAttr":$subroutine_storage,
    // Marks the storage of a subroutine that some process waits for or writes
    // with a nonblocking assignment, in a design with DPI exports.
    "::mlir::UnitAttr":$awaited_storage,
    // Marks the storage of an argument or the return variable of a static
    // subroutine whose body keeps the variable in a private copy. VPI and value
    // change dumps cannot see its value (IEEE 1800-2023 13.4.2, 21.7, 38.15).
    "::mlir::UnitAttr":$unstored_variable,
    // The descriptors of the static variables that hold the arguments of a
    // function, whatever their directions, where other code can use them (IEEE
    // 1800-2023 13.3.1, 13.4.2). A caller that must not write can have private
    // ones instead.
    "::mlir::DenseI64ArrayAttr":$static_arguments,
    "::mlir::IntegerAttr":$this_argument,
    // A point/cross selection qualifies static storage; it is not a value
    // field.
    "::mlir::UnitAttr":$type_option_item_qualifier,
    // `#simulation.virtual_interface_callee` entries.
    "::mlir::ArrayAttr":$virtual_interface_callees,
    // `#simulation.virtual_interface_event` entries of an interface scope.
    "::mlir::ArrayAttr":$virtual_interface_clock_events,
    "::mlir::StringAttr":$virtual_interface_clocking_output,
    // The output and ref ports of an interface scope that are the variable they
    // connect to, as `#simulation.virtual_interface_port` entries.
    "::mlir::ArrayAttr":$virtual_interface_ports,
    "::mlir::StringAttr":$virtual_interface_member,
    // Names the interface member whose elaborated instance owns a child scope.
    // This avoids recovering escaped or indexed identifiers from display paths
    // when a virtual-interface member selects another interface instance.
    "::mlir::StringAttr":$clocking_sample_block,
    "::mlir::StringAttr":$virtual_interface_parent_member,
    // Ordered nested-interface selections omitted from a flattened semantic
    // call receiver, as `#simulation.virtual_interface_member` entries.
    "::mlir::ArrayAttr":$virtual_interface_receiver_members,
    // On the design, until its code units are lowered: the names of the ref
    // arguments and modport ports that can refer to 2-state bits whose storage
    // holds X or Z bits, such as a member of an untagged union
    // (IEEE 1800-2023 6.11.2, 7.3).
    "::mlir::ArrayAttr":$unknown_bit_references,
    "::mlir::UnitAttr":$void_function,
    // An always_comb or always_latch that passes a variable by ref to a
    // subroutine that may write it, directly or through the ones it calls.
    "::mlir::UnitAttr":$passes_writable_reference,

    // Descriptors, hierarchy and VPI identity.

    // An exclusive slot whose initializer can be recreated at every
    // activation: mutable lanes are defined before reads, and all other lanes
    // keep defaults.
    "::mlir::UnitAttr":$activation_default_slot,
    // Frozen by the bytecode encoder from complete call-closure effect
    // analysis. Recomputed whenever the bytecode image is rebuilt.
    "::mlir::UnitAttr":$bytecode_read_only,
    "::mlir::TypeAttr":$descriptor_aggregate_type,
    "::mlir::IntegerAttr":$descriptor_id,
    "::mlir::DenseI64ArrayAttr":$descriptor_indices,
    "::mlir::IntegerAttr":$descriptor_low,
    "::mlir::IntegerAttr":$descriptor_packed_low,
    "::mlir::TypeAttr":$descriptor_root_type,
    // Marks a process-lifetime `simulation.ref.alloc` copy of an exclusive root
    // that is flushed back to that root at every suspension and return. Its
    // contents at any resumption equal a fresh load of the root.
    "::mlir::UnitAttr":$flushed_private_slot,
    // Marks a call into compiled code that cannot reach a GC poll.
    "::mlir::UnitAttr":$gc_poll_free,
    "::mlir::StringAttr":$hierarchical_name,
    // Code unit that could not be lowered: the innermost statement that failed,
    // for a compile that ends without another error.
    "::mlir::LocationAttr":$failed_statement,
    // Design: the authored spelling of each compiler path with private
    // components (ClassPath.h), keyed by that path, as the frontend recorded
    // it. Design images name reflected objects by this spelling.
    "::mlir::DictionaryAttr":$display_paths,
    "::mlir::UnitAttr":$rematerialized,
    "::mlir::FlatSymbolRefAttr":$vpi_anchor,
    // Exact immutable statement occurrence retained across fork outlining.
    "::mlir::IntegerAttr":$vpi_statement_id,
    // Exact procedural owner of a property specification.
    "::mlir::IntegerAttr":$vpi_statement_owner,
    // Nearest named block of a static named event declared inside one.
    "::mlir::IntegerAttr":$vpi_statement_scope,
    // Exact source call declaration, including calls nested in expressions.
    "::mlir::FlatSymbolRefAttr":$vpi_call_site,
    // Exact net whose generated call invokes its retained resolution function.
    "::mlir::IntegerAttr":$vpi_resolution_net,
    // The storage IDs of the --vpi=full delay cells, 2-state i64 words of the
    // design's state, that hold the active delays of a VPI-writable primitive
    // (rise, fall, turn-off) or timing check (its limits in argument order)
    // (IEEE 1800-2023 38.32). On the object's anchor they are the words
    // vpi_put_delays stores; on a code unit, the words that unit loads instead
    // of constant delays.
    "::mlir::DenseI64ArrayAttr":$vpi_delay_cells,
    // An output drive of a VPI-writable gate without delays: the site its
    // bytecode schedules through once VPI gives the gate delays.
    "::talos::sim::VPIDelaySiteAttr":$vpi_delay_site,
    // On the anchor of such a gate: (driver ID, inertial component) pairs of
    // its output drivers. The polarity banks of an output share a component.
    "::mlir::DenseI64ArrayAttr":$vpi_delay_site_drivers,
    // A gate's one to three effective delays in design-precision ticks.
    "::mlir::DenseI64ArrayAttr":$vpi_primitive_delays,
    // The continuous code unit that drives a VPI-writable gate's outputs.
    "::mlir::IntegerAttr":$vpi_primitive_delay_code_unit,
    // The gate anchor whose delays a continuous code unit reads. On the
    // function of a gate without delays: the gate whose drives it marks with
    // vpi_delay_site.
    "::mlir::FlatSymbolRefAttr":$vpi_primitive_delay_source,
    // A gate's active corner index followed by its min, typ, and max delays.
    "::mlir::DenseI64ArrayAttr":$vpi_primitive_delay_corners,
    // The active phase and corner policy of a VPI-writable gate's delays.
    "::mlir::IntegerAttr":$vpi_primitive_delay_write_policy,
    // A source timing check whose operands and limits can be lowered.
    "::mlir::UnitAttr":$basic_timing_check,
    // On a semantic variable: it stores a parameter, whose value every other
    // static initializer may read. Its place among the stored parameters,
    // which comes after that of each one that its own value reads.
    "::mlir::IntegerAttr":$stored_parameter,
    // A timing check's effective limits in design-precision ticks.
    "::mlir::DenseI64ArrayAttr":$vpi_timing_check_limits,
    // A timing check's active corner index followed by its min, typ, and max limits.
    "::mlir::DenseI64ArrayAttr":$vpi_timing_check_limit_corners,
    // The final retained timing-check argument is the notifier.
    "::mlir::UnitAttr":$vpi_timing_check_has_notifier,
    // The active phase and corner policy of a VPI-writable timing check.
    "::mlir::IntegerAttr":$vpi_timing_check_write_policy,
    // Exact declaration and remapped source type retained until unit lowering.
    // A UDP instance references its exact Slang declaration. Its authored
    // rows are kept independently of the normalized execution table.
    "::mlir::SymbolRefAttr":$vpi_udp_definition,
    "::mlir::ArrayAttr":$vpi_udp_rows,
    "::mlir::LocationAttr":$vpi_udp_initial,
    "::mlir::DenseI16ArrayAttr":$vpi_udp_row,
    "::mlir::FlatSymbolRefAttr":$vpi_local,
    "::talos::sim::VPITypeSemanticsAttr":$vpi_declared_type,
    "::talos::sim::VPIIODirectionAttr":$vpi_io_direction,
    // Exact owning enum typespec for a constant expression occurrence.
    "::mlir::FlatSymbolRefAttr":$vpi_enum_typespec,
    // A constant expression occurrence written as a string literal (IEEE
    // 1800-2023 37.42 detail 8: vpiConstType vpiStringConst).
    "::mlir::UnitAttr":$vpi_string_constant,
    // Ordinal in the source aggregate's member inventory.
    "::mlir::IntegerAttr":$vpi_expression_member_index,
    // Exact procedural activation boundary retained until frame ABI lowering.
    "::mlir::UnitAttr":$vpi_frame_instrumentation,
    "::mlir::BoolAttr":$vpi_automatic,
    "::mlir::BoolAttr":$vpi_cell_instance,
    // A generate construct whose name was synthesized during elaboration.
    "::mlir::UnitAttr":$vpi_implicit_generate,
    // Distinguishes a statement label from a named block containing it.
    "::mlir::BoolAttr":$vpi_assertion_label,
    // The bound semantic timing node used by a concurrent assertion.
    "::mlir::IntegerAttr":$vpi_assertion_clock,
    // A previously selected ambient event can be rebound at a checker site.
    "::mlir::BoolAttr":$vpi_assertion_clock_inferred,
    // Whether any semantic leading term needs an inferred clock.
    "::mlir::BoolAttr":$vpi_assertion_clock_origin,
    // Annex E directive state in force at the module declaration: the VPI
    // delay mode constant (vpiDelayModeNone when no directive applies), the
    // `default_decay_time operand in module time units (infinity for
    // `infinite), and the `default_trireg_strength operand.
    "::mlir::IntegerAttr":$vpi_def_delay_mode,
    "::mlir::FloatAttr":$default_decay_time,
    "::mlir::IntegerAttr":$default_trireg_strength,
    "::mlir::StringAttr":$vpi_definition_name,
    "::mlir::IntegerAttr":$vpi_def_net_type,
    "::mlir::IntegerAttr":$vpi_unconn_drive,
    // The bound default clocking block of an elaborated instance body.
    "::mlir::SymbolRefAttr":$vpi_default_clocking,
    // FlatSymbolRefAttr naming the immutable relation-backed anchor that owns
    // the public VPI identity of executable named-event-array storage. The
    // storage remains in the execution layout but is omitted from the VPI
    // object inventory.
    "::mlir::FlatSymbolRefAttr":$vpi_identity_delegated,
    // Storage: control state a pass introduced, not a variable of the design.
    // It stays in the execution layout, but the design database omits it, so
    // neither VPI (IEEE 1800-2023 37.17) nor a waveform dump (21.7.1.2) names,
    // reads or writes it.
    "::mlir::UnitAttr":$internal_state,
    // Original untyped-mailbox argument: exact immutable box type identity.
    "::mlir::FlatSymbolRefAttr":$vpi_box_type,
    // Exact frontend enum identity retained solely to reconnect a value object
    // to its anonymous enum typespec in the immutable VPI relation image.
    "::mlir::IntegerAttr":$vpi_source_type_identity,
    "::mlir::BoolAttr":$vpi_top,

    // Enumeration methods, dynamic casts and $dumpports.
    "::mlir::UnitAttr":$dumpports_scope,
    "::mlir::ArrayAttr":$dynamic_cast_enum_values,
    "::mlir::UnitAttr":$dynamic_cast_task,
    "::mlir::ArrayAttr":$enum_format_names,
    "::mlir::ArrayAttr":$enum_format_values,
    // `#simulation.enum_format` inventories of the enum types an output
    // operand's assignment pattern can reach (IEEE 1800 21.2.1.6).
    "::mlir::ArrayAttr":$enum_formats,
    "::mlir::ArrayAttr":$enum_method_names,
    "::mlir::ArrayAttr":$enum_method_values,
    // Exact shared declaration together with its elaborated instance context.
    "::talos::sim::VPIObjectRefAttr":$vpi_definition_member,
    // Raw exact identifier of an unqualified source expression leaf. This is
    // not a hierarchical path or pre-escaped text; absence means unavailable.
    "::mlir::StringAttr":$vpi_expression_identifier,
    // A reusable element constraint plan for a container with a live size.
    "::talos::sim::RandomContainerAttr":$random_element_plan_container,
    // Foreach dimension dictionaries whose keys are bound to the current entry.
    "::mlir::ArrayAttr":$random_element_plan_dimensions,
    "::talos::sim::RandomClassElementPlanAttr":$random_class_element_plan,
    // Candidate size property whose value is settled before this element plan.
    "::mlir::IntegerAttr":$random_element_plan_size
  );
}

#endif // TALOS_DIALECT_SIMULATION_SIMULATIONDIALECT_TD
