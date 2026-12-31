// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A ref formal of a task may be a direct reference with no design
// descriptor. Writes through another alias and the original variable
// must both reach the wait (9.4.2.2, 13.5.2).
module top;
  int rows[$][$];
  task automatic watch(ref int r[$][$]);
    forever @* $display("at %0d size %0d", $time, r.size());
  endtask
  task automatic forward_it(ref int r[$][$]);
    watch(r);
  endtask
  task automatic edit(ref int row[$]);
    row[0]++;
  endtask
  initial #0 forward_it(rows);
  initial begin
    rows.push_back({1});
    #1 edit(rows[0]);
    #1 rows.push_back({2});
    #1 rows.delete(0);
    #1 $finish;
  end
endmodule
// CHECK: at 1 size 1
// CHECK-NEXT: at 2 size 2
// CHECK-NEXT: at 3 size 1
