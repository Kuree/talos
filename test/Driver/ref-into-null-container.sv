// RUN: talos -O3 %s -o %t && %t 2>&1 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc 2>&1 | FileCheck %s

// A reference into an element whose array is not allocated yet allocates that
// array in the element (IEEE 1800-2023 7.8.7, 13.5.2). Passing the element
// itself first leaves an empty array there.
module top;
  typedef struct { int t[int]; int v; } row_t;
  int rows[][int], queue[$][int], map[int][int], none[int];
  int deep[int][string][int];
  row_t records[];

  task automatic add(ref int x); x += 3; endtask
  task automatic look(ref int a[int]); endtask

  initial begin
    // CHECK-NOT: warning
    // CHECK: rows 3 1 0
    rows = new[2];
    add(rows[1][3]);
    $display("rows %0d %0d %0d", rows[1][3], rows[1].num(), rows[0].num());
    // CHECK-NEXT: map 3 1 1
    look(map[4]);
    add(map[4][5]);
    $display("map %0d %0d %0d", map[4][5], map.num(), map[4].num());
    // CHECK-NEXT: queue 7 1
    queue.push_back(none);
    add(queue[0][3]);
    queue[0][3] += 4;
    $display("queue %0d %0d", queue[0][3], queue[0].num());
    // CHECK-NEXT: records 3 1
    records = new[2];
    add(records[1].t[3]);
    $display("records %0d %0d", records[1].t[3], records[1].t.num());
    // CHECK-NEXT: deep 6 1 1 1
    add(deep[1]["a"][2]);
    add(deep[1]["a"][2]);
    $display("deep %0d %0d %0d %0d", deep[1]["a"][2], deep.num(),
             deep[1].num(), deep[1]["a"].num());
  end
endmodule
