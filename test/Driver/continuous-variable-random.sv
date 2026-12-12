// RUN: talos -O3 --vpi=off --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s --match-full-lines
module top;
  bit src;
  logic q;
  string saved;
  function automatic logic sample(input bit x);
    process p;
    p = process::self();
    if ($time == 0) begin
      p.srandom(42);
      saved = p.get_randstate();
    end else
      $display("same=%0b", p.get_randstate() == saved);
    return x;
  endfunction
  assign #2 q = sample(src);
  initial begin
    #1 assert (q === 1'bx) else $fatal(1, "initial q=%b", q);
    #3 src=1;
    #4 src=0;
    #4 $display("q=%b",q);
  end
endmodule
// CHECK: same=1
// CHECK-NEXT: same=1
// CHECK-NEXT: q=0
