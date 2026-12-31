// RUN: not talos -O3 -DSTROBE %s -o %t 2>&1 | FileCheck %s --check-prefix=STROBE --implicit-check-not=simulation.
// RUN: not talos -O0 -DMONITOR %s -o %t 2>&1 | FileCheck %s --check-prefix=MONITOR --implicit-check-not=simulation.
// RUN: talos -O3 -DPROPERTY %s -o %t && not %t 2>&1 | FileCheck %s --check-prefix=PROPERTY --implicit-check-not=simulation.
// RUN: not talos -O3 -DIMPORT %s -o %t 2>&1 | FileCheck %s --check-prefix=IMPORT --implicit-check-not=simulation.

// No variable can be written in the Postponed region, where $strobe and
// $monitor call their functions (IEEE 1800-2023 4.4.2.9, 21.2.2, 21.2.3). The
// error is at the write and names the variable.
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
`ifdef IMPORT
  import "DPI-C" function int probe();
`endif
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
    // STROBE: error: {{.*}}function 'add' changes 'top.step.k' during $strobe
    $strobe("%0d", get());
`endif
`ifdef MONITOR
    // MONITOR: error: {{.*}}function 'sum' changes 'top.total' during $monitor
    $monitor("%0d", sum());
`endif
`ifdef PROPERTY
    // PROPERTY: error: {{.*}}function 'next' changes object property 'count' of the design during $strobe
    $strobe("%0d", c.next());
`endif
`ifdef IMPORT
    // IMPORT: error: {{.*}}calls impure DPI import 'probe' during $strobe
    $strobe("%0d", probe());
`endif
  end
endmodule
