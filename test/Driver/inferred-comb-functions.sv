// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

package P; int g; endpackage
interface I;
  int x;
  function automatic int f; return P::g+x; endfunction
endinterface
module top;
  I a(),b();
  virtual I v=a;
  bit [7:0] d;
  wire [7:0] w=d;
  event e,f;
  event q[$]='{e,f};
  int runs,act,virtual_calls,bits_read,unused;
  function automatic int action; return unused; endfunction
  function automatic bit ready(input event arg);
    event local_copy=arg;
    return local_copy.triggered;
  endfunction
  always_comb begin
    if(ready(q[0])) runs++;
  end
  always_comb begin
    if(0) assert(1) $display(action());
    act++;
  end
  always_comb begin
    if (0) $display(v.f());
    virtual_calls++;
  end
  always_latch if(w[7] || !w[0]) bits_read++;
  initial begin
    #1 ->e; a.x=1; unused=1; d=2;
    #1 ->f; P::g=4; d=3;
    #1 ->e; v=b; d=131;
    #1 $display("%0d %0d %0d %0d",runs,act,virtual_calls,bits_read);
    $finish(0);
  end
endmodule
// CHECK: 2 1 3 2
