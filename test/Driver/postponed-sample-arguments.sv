// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Only the Active block event writes the visible argument. The other
// block event and the clocked strobe sample each see 6 in a private
// argument (4.4.2.9, 19.3).
// CHECK: active 2
// CHECK-NEXT: tick 1
// CHECK-NEXT: final 2 100 100
module top;
  int value = 2;
  bit clk;
  function automatic int tick(); return 1; endfunction
  function int count(int n); return n + 1; endfunction
  covergroup G @@(begin tick);
    coverpoint count(value) { bins first = {3}; bins last = {7}; }
  endgroup
  covergroup H @(posedge clk);
    type_option.strobe = 1;
    coverpoint count(value) { bins last = {7}; }
  endgroup
  G g = new;
  H h = new;
  initial begin
    void'(tick());
    $display("active %0d", count.n);
    value = 6;
    #1 clk = 1;
    $strobe("tick %0d", tick());
    #1 $display("final %0d %0d %0d", count.n, g.get_inst_coverage(),
                h.get_inst_coverage());
  end
endmodule
