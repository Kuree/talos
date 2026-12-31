// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: not %t +WRITE 2>&1 | FileCheck %s --check-prefix=ERROR --implicit-check-not=after
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s
// RUN: not %t +WRITE 2>&1 | FileCheck %s --check-prefix=ERROR --implicit-check-not=after

// A strobe sample reads the flag at the end of the time slot (4.4.2.9).
// CHECK: after 5 100
// ERROR: changes object property 'n' of the design during covergroup sampling
module top;
  class A;
    int n = 5;
    function int f(bit change);
      if (change) ++n;
      return n;
    endfunction
  endclass
  A a = new;
  bit clk, update;
  covergroup G @(posedge clk);
    type_option.strobe = 1;
    cp: coverpoint a.f(update) { bins hit = {5}; }
  endgroup
  G g = new;
  initial begin
    update = 1;
    #1 clk = 1;
    update = $test$plusargs("WRITE");
    #1 $display("after %0d %0.0f", a.n, g.get_inst_coverage());
  end
endmodule
