// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: not %t +SHARED 2>&1 | FileCheck %s --check-prefix=ERROR --implicit-check-not=after
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s
// RUN: not %t +SHARED 2>&1 | FileCheck %s --check-prefix=ERROR --implicit-check-not=after

// A ref can select a member of a covergroup's option struct (13.5.2,
// 19.10). Only the instance made by this evaluation may change (4.4.2.9).
// CHECK: own 23
// CHECK-NEXT: after 1
// ERROR: function 'set' changes a covergroup option of the design during $strobe
module top;
  bit b;
  covergroup G;
    cp: coverpoint b;
  endgroup
  G shared = new;
  function automatic void set(ref int weight, ref string label);
    weight += 22;
    label = "updated";
  endfunction
  function automatic int get();
    G g = new;
    if ($test$plusargs("SHARED")) g = shared;
    set(g.option.weight, g.option.comment);
    return g.option.comment == "updated" ? g.option.weight : 0;
  endfunction
  initial begin
    $strobe("own %0d",get());
    #1 $display("after %0d",shared.option.weight);
  end
endmodule
