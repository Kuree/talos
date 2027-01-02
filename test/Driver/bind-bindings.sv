// Bind provenance is useful independently of configuration selection. The
// target, inserted instance, and inserted descendants are distinguished.
// RUN: talos -emit-bindings %s \
// RUN:   | FileCheck %s --check-prefix=REPORT
// RUN: talos -emit-raw-talos -emit-bindings %s \
// RUN:   | FileCheck %s --check-prefix=REPORT
// RUN: talos -emit-bindings -emit-raw-talos %s \
// RUN:   | FileCheck %s --check-prefix=LAST-SLANG
// RUN: talos -emit-talos %s \
// RUN:   | FileCheck %s --check-prefix=TALOS \
// RUN:       --implicit-check-not=is_from_bind \
// RUN:       --implicit-check-not=is_below_bind \
// RUN:       --implicit-check-not=selected_cell

module child;
endmodule

module probe;
  child nested();
endmodule

module target;
endmodule

checker nested_checker();
endchecker

checker bound_checker();
  nested_checker nested();
endchecker

module bind_bindings;
  target selected();
endmodule

bind target probe inserted();
bind target bound_checker inserted_checker();

// REPORT: binding bind_bindings.selected -> work.target bind-target
// REPORT-NEXT: binding bind_bindings.selected.inserted -> work.probe from-bind
// REPORT-NEXT: binding bind_bindings.selected.inserted.nested -> work.child below-bind
// REPORT-NEXT: binding bind_bindings.selected.inserted_checker -> work.bound_checker from-bind
// REPORT-NEXT: binding bind_bindings.selected.inserted_checker.nested -> work.nested_checker below-bind

// LAST-SLANG: talos.sv.symbol.checker_instance @{{[^ ]+}} <{
// LAST-SLANG-SAME: is_from_bind = true
// LAST-SLANG-SAME: selected_cell = "work.bound_checker"
// LAST-SLANG: talos.sv.symbol.checker_instance @{{[^ ]+}} <{
// LAST-SLANG-SAME: is_below_bind = true
// LAST-SLANG-SAME: selected_cell = "work.nested_checker"

// The checker inventory survives semantic conversion, while opt-in report
// provenance does not enter executable IR.
// TALOS: talos.sv.symbol.checker_instance
// TALOS: talos.sv.symbol.checker_instance
