// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The event triggers twice. Its triggered state expires silently. A mailbox
// count wakes wait but only the mailbox variable wakes @*. A fixed-size
// query names an operand even though it need not evaluate it.
module top;
  event e;
  mailbox #(int) m=new, other=new;
  int x, s, b, ms, mb, w, qs, qb;
  initial #0 forever @* begin void'(e.triggered); s++; end
  always_comb begin void'(e.triggered); b++; end
  initial #0 forever @* begin void'(m.num()); ms++; end
  always_comb begin void'(m.num()); mb++; end
  initial begin wait(m.num()>0); w++; end
  initial #0 forever @* begin void'($bits(x)); qs++; end
  always_comb begin void'($bits(x)); qb++; end
  task automatic show();
    #1 $display("%0d %0d | %0d %0d %0d | %0d %0d",s,b,ms,mb,w,qs,qb);
  endtask
  initial begin
    show();
    ->e; m.put(5); show();
    m=other; x=1; show();
    ->e; m.put(6); show();
    show();
    $finish(0);
  end
endmodule
// CHECK: 0 1 | 0 1 0 | 0 1
// CHECK-NEXT: 1 2 | 0 1 1 | 0 1
// CHECK-NEXT: 1 2 | 1 1 1 | 1 1
// CHECK-NEXT: 2 3 | 1 1 1 | 1 1
// CHECK-NEXT: 2 3 | 1 1 1 | 1 1
