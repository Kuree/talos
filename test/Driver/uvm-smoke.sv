// This smoke test uses the small mock UVM API under Inputs/mock_uvm. Its
// purpose is to keep UVM-shaped frontend constructs in the driver test suite
// without importing the external UVM source tree.
//
// RUN: talos -emit-talos --single-unit -I%S/Inputs/mock_uvm \
// RUN:   %S/Inputs/mock_uvm/uvm_pkg.sv %s \
// RUN:   | FileCheck %s --check-prefix=SLANG
// RUN: talos -emit-talos --single-unit -I%S/Inputs/mock_uvm \
// RUN:   %S/Inputs/mock_uvm/uvm_pkg.sv %s | talos-opt \
// RUN:   | FileCheck %s --check-prefix=TALOS
//
// Each semantic scope is IsolatedFromAbove, so MLIR verifies the module with
// its thread pool. Multithreaded verification (the default) must accept the
// UVM-shaped hierarchy and produce exactly the same IR as a single-threaded
// run; a difference or failure would mean a scope leaks state across its
// isolation boundary.
// RUN: talos -emit-talos --single-unit -I%S/Inputs/mock_uvm \
// RUN:   %S/Inputs/mock_uvm/uvm_pkg.sv %s \
// RUN:   | talos-opt --mlir-disable-threading > %t.single
// RUN: talos -emit-talos --single-unit -I%S/Inputs/mock_uvm \
// RUN:   %S/Inputs/mock_uvm/uvm_pkg.sv %s | talos-opt > %t.threaded
// RUN: diff %t.single %t.threaded

`include "uvm_macros.svh"

import uvm_pkg::*;

class smoke_test extends uvm_test;
  `uvm_component_utils(smoke_test)

  function new(string name = "smoke_test", uvm_component parent = null);
    super.new(name, parent);
  endfunction

  virtual task run_phase(uvm_phase phase);
    phase.raise_objection(this);
    `uvm_info("SMOKE", "running mock UVM test", UVM_LOW)
    #1ns;
    phase.drop_objection(this);
  endtask
endclass

module uvm_smoke;
  initial begin
    uvm_phase phase;
    smoke_test test_instance;

    phase = new("run");
    test_instance = new("smoke_test");
    test_instance.run_phase(phase);
  end
endmodule

// SLANG: talos.sv.type.class_type @{{[^ ]+}} <{{.*}}hierarchical_name = "uvm_pkg::uvm_object"
// SLANG: talos.sv.type.class_type @{{[^ ]+}} <{{.*}}hierarchical_name = "uvm_pkg::uvm_phase"
// SLANG: talos.sv.type.class_type @{{[^ ]+}} <{{.*}}hierarchical_name = "uvm_pkg::uvm_component"
// SLANG: talos.sv.type.class_type @{{[^ ]+}} <{{.*}}hierarchical_name = "uvm_pkg::uvm_test"
// SLANG: talos.sv.type.class_type @{{[^ ]+}} <{{.*}}hierarchical_name = "smoke_test"
// SLANG: talos.sv.symbol.subroutine @{{[^ ]+}} <{{.*}}hierarchical_name = "smoke_test::run_phase"
// SLANG: talos.sv.timing.delay
// SLANG: talos.sv.symbol.instance @{{[^ ]+}} <{{.*}}hierarchical_name = "uvm_smoke"

// TALOS: talos.sv.type.class_type @{{[^ ]+}} <{{.*}}hierarchical_name = "uvm_pkg::uvm_object"
// TALOS: talos.sv.type.class_type @{{[^ ]+}} <{{.*}}hierarchical_name = "uvm_pkg::uvm_phase"
// TALOS: talos.sv.type.class_type @{{[^ ]+}} <{{.*}}hierarchical_name = "smoke_test"
// TALOS: talos.sv.symbol.subroutine @{{[^ ]+}} <{{.*}}hierarchical_name = "smoke_test::run_phase"
// TALOS: talos.sv.timing.delay
// TALOS: talos.sv.symbol.instance @{{[^ ]+}} <{{.*}}hierarchical_name = "uvm_smoke"
// TALOS: !talos.class_handle<@{{.*}}smoke_test>
// TALOS-NOT: slang.
