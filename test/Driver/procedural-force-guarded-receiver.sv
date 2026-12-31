// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A constant select must not dereference the null owner of a skipped
// read. The owner remains an input across reassignment (4.9.2).
class Link;
  Link next_link[2];
  int x;
endclass
module top;
  Link h, saved;
  int y;
  function automatic int read();
    if (h == null) return 0;
    return h.next_link[1].x;
  endfunction
  initial begin
    saved = new;
    saved.next_link[1] = new;
    saved.next_link[1].x = 5;
    force y = read();
    #1 $display("%0d", y);
    h = saved;
    #1 $display("%0d", y);
    h = null;
    #1 saved.next_link[1].x = 7;
    #1 $display("%0d", y);
    h = saved;
    #1 $display("%0d", y);
    // CHECK: 0
    // CHECK-NEXT: 5
    // CHECK-NEXT: 0
    // CHECK-NEXT: 7
  end
endmodule
