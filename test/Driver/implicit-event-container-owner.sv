// RUN: talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// IEEE 1800-2023 7.10, 9.4.2, 9.4.2.2, 13.5.2: in-place container mutations
// notify their owning variable or class property only when the value changes,
// waking @* on the enclosing aggregate while ignoring unchanged writes.
// CHECK: W1
// CHECK-NEXT: W3
// CHECK-NEXT: W4
// CHECK-NEXT: W6
// CHECK-NEXT: END

class Box;
  struct {
    int tag;
    int rows[$][$];
  } s;
endclass

module top;
  Box b = new;
  int q[$];
  int z;

  task automatic bump_row(ref int row[$]);
    row[0]++;
  endtask

  initial #0 forever @* begin
    $display("W%0d", $time);
    z = b.s.tag + q.size();
  end

  initial begin
    q = '{1, 2};
    b.s.rows.push_back('{10, 20});
    b.s.rows.push_back('{30, 40});
    #1 q.push_back(3);
    #1 q[0] = 1;
    #1 bump_row(b.s.rows[1]);
    #1 q.reverse();
    #1 q.delete(99);
    #1 q.delete();
    #1 q.delete();
    #1 $display("END");
    $finish;
  end
endmodule
