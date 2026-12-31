// RUN: not talos -O3 -DSTROBE %s -o %t 2>&1 | FileCheck %s --check-prefix=STROBE --implicit-check-not=simulation.
// RUN: not talos -O0 -DMONITOR %s -o %t 2>&1 | FileCheck %s --check-prefix=MONITOR --implicit-check-not=simulation.
// RUN: not talos -O3 -DPROPERTY %s -o %t 2>&1 | FileCheck %s --check-prefix=PROPERTY --implicit-check-not=simulation.
// RUN: not talos -O3 -DIMPORT %s -o %t 2>&1 | FileCheck %s --check-prefix=IMPORT --implicit-check-not=simulation.

// No variable can be written in the Postponed region, where $strobe and
// $monitor call their functions (IEEE 1800-2023 4.4.2.9, 21.2.2, 21.2.3). The
// error is at the call and names the variable.
module top;
  int total;
  class C;
    int count;
    function int next();
      count++;
      return count;
    endfunction
  endclass
  C c = new;
  import "DPI-C" function int probe();
  function int step();
    static int k = 10;
    return k;
  endfunction
  function automatic void add(ref int v);
    v += 5;
  endfunction
  function automatic int get();
    add(step.k);
    return step.k;
  endfunction
  function automatic int sum();
    total++;
    return total;
  endfunction
  initial begin
`ifdef STROBE
    // STROBE: postponed-changes-variable.sv":[[@LINE+2]]:{{[0-9]+}}): error: this changes 'top.step.k', which is not allowed in the Postponed region
    // STROBE-NEXT: postponed-changes-variable.sv":25:{{[0-9]+}}): note: it happens here
    $strobe("%0d", get());
`endif
`ifdef MONITOR
    // MONITOR: postponed-changes-variable.sv":[[@LINE+2]]:{{[0-9]+}}): error: this changes 'top.total', which is not allowed in the Postponed region
    // MONITOR-NEXT: postponed-changes-variable.sv":32:{{[0-9]+}}): note: it happens here
    $monitor("%0d", sum());
`endif
`ifdef PROPERTY
    // PROPERTY: postponed-changes-variable.sv":[[@LINE+1]]:{{[0-9]+}}): error: this changes 'count', which is not allowed in the Postponed region
    $strobe("%0d", c.next());
`endif
`ifdef IMPORT
    // IMPORT: postponed-changes-variable.sv":[[@LINE+1]]:{{[0-9]+}}): error: this calls 'probe', an import that is not pure, which is not allowed in the Postponed region
    $strobe("%0d", probe());
`endif
  end
endmodule
