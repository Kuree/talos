// RUN: %target_clang %target_pic -c %S/Inputs/native_aot_dpi_host.c -o %t.o
// RUN: talos -O3 --vpi=off --mlir-timing %s %t.o -o %t.aot 2> %t.timing
// RUN: FileCheck %s --check-prefix=PLAN < %t.timing
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.aot 2>&1 | FileCheck %s
// RUN: talos -O3 --vpi=full -DOPAQUE --mlir-timing %s %t.o -o %t.full 2> %t.full.timing
// RUN: FileCheck %s --check-prefix=FULL < %t.full.timing
// RUN: %t.full | FileCheck %s --check-prefix=FULL-OUT

// IEEE 1800-2023 35.5.3: a context import may call any export. This export
// reads no design state and VPI is off, so the process calling the imports
// stays in the native AOT plan, and native lowering, after rewrites that
// drop compute-graph effect summaries, admits the same actors as planning.
// With OPAQUE the export reads design state, so the import may reenter
// SystemVerilog and its process is withheld (a VPI write from it would not
// be: H.9.5, 38.34); every remaining fanout entry is the periodic clock's own
// alias, leaving a generated coordinator nothing to execute. Auto must choose
// the generic scheduler before packed NBA lowering instead of failing later.

// FULL: partial eval disabled: no generated executor
// FULL-NOT: error
// FULL-OUT: count=9

// PLAN-NOT: withheld actor
// PLAN: talos native eligibility: eligible=1 fully_eligible=1
// PLAN-NOT: withheld actor
// CHECK: count=9
// CHECK: talos-signal-diagnostics
// CHECK-SAME: aot_node_executions={{[1-9][0-9]*}}
// CHECK-SAME: aot_fallbacks=0

module native_aot_dpi_context_import;
  import "DPI-C" context function void start();
  import "DPI-C" context function int scan();
  int count;
  export "DPI-C" function get_period;
  function int get_period();
`ifdef OPAQUE
    return count >= 0 ? 1000 : 0;
`else
    return 1000;
`endif
  endfunction
  bit clk;
  always #5 clk = ~clk;
  always @(negedge clk) begin
    start();
    count <= count + scan();
  end
  initial begin
    #100 $display("count=%0d", count);
    $finish;
  end
endmodule
