// RUN: talos -O3 %s -o %t && %t --seed=7 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc --seed=7 | FileCheck %s

// With w inactive, f(w) is state. Its row connects all three bits before
// the call that reads v[0] (IEEE 1800-2023 18.5.11, 18.8).
module top;
  class C;
    rand bit [2:0] v;
    rand bit y, w;
    function bit f(bit u); return u; endfunction
    constraint c {
      v[0] == (v[1] ^ f(w));
      v[1] == v[2];
      v[2] == 1;
      y == f(v[0]);
    }
  endclass
  C t = new;
  int successes;
  initial begin
    t.w.rand_mode(0);
    repeat (64) begin
      if (t.randomize() && t.v == (t.w ? 6 : 7) && t.y == !t.w)
        successes++;
      t.w = !t.w;
    end
    $display("successes %0d", successes);
  end
endmodule
// CHECK: successes 64
