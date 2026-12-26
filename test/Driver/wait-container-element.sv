// RUN: talos --execution-tier=native -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.4.3: the condition of a wait statement may be the element of
// a queue, a dynamic or an associative array alone, also of a row that a ref
// argument names (7.4.4, 13.5.2), a bit of an element, or a character of a
// string (6.16). The process waits until it is true.
class Holder;
  bit queue[$] = '{0};
  task automatic listen();
    wait (queue[0]) $display("own member %0t", $time);
  endtask
endclass

module top;
  typedef bit row_t[$];
  typedef struct { bit [1:0] flag; } item_t;
  bit queue[$] = '{0};
  bit dynamic[] = '{0};
  bit map[int] = '{3: 0};
  bit names[string] = '{"a": 0};
  bit fixed[2][$] = '{'{0}, '{0}};
  item_t items[$] = '{'{0}};
  logic four[$] = '{1'bx};
  bit [3:0] vector[$] = '{0};
  string text = "a";
  row_t grid[$] = '{'{0}};
  Holder holder = new;
  task automatic listen(ref row_t row);
    wait (row[0]) $display("ref %0t", $time);
  endtask
  initial #1 wait (queue[0]) $display("queue %0t", $time);
  initial #1 wait (dynamic[0]) $display("dynamic %0t", $time);
  initial #1 wait (map[3]) $display("map %0t", $time);
  initial #1 wait (names["a"]) $display("names %0t", $time);
  initial #1 wait (fixed[1][0]) $display("fixed %0t", $time);
  initial #1 wait (items[0].flag) $display("struct %0t", $time);
  initial #1 wait (four[0]) $display("four %0t", $time);
  initial #1 wait (vector[0][2]) $display("bit %0t", $time);
  initial #1 wait (text[1]) $display("text %0t", $time);
  initial #1 wait (grid[0][0]) $display("row %0t", $time);
  initial #1 listen(grid[0]);
  initial #1 wait (holder.queue[0]) $display("member %0t", $time);
  initial #1 holder.listen();
  // The element comes into being.
  initial #1 wait (queue[1]) $display("pushed %0t", $time);
  initial begin
    #2 queue[0] = 1;
    #1 dynamic[0] = 1;
    #1 map[3] = 1;
    #1 names["a"] = 1;
    #1 fixed[0][0] = 1;
    #1 fixed[1][0] = 1;
    #1 items[0].flag = 2;
    #1 four[0] = 0;
    #1 four[0] = 1;
    #1 vector[0] = 3;
    #1 vector[0] = 4;
    #1 text = "";
    #1 text = "ab";
    #1 grid[0][0] = 1;
    #1 holder.queue[0] = 1;
    #1 queue.push_back(1);
  end
endmodule

// CHECK: queue 2
// CHECK-NEXT: dynamic 3
// CHECK-NEXT: map 4
// CHECK-NEXT: names 5
// CHECK-NEXT: fixed 7
// CHECK-NEXT: struct 8
// CHECK-NEXT: four 10
// CHECK-NEXT: bit 12
// CHECK-NEXT: text 14
// CHECK-DAG: row 15
// CHECK-DAG: ref 15
// CHECK-DAG: {{^}}member 16
// CHECK-DAG: own member 16
// CHECK: pushed 17
