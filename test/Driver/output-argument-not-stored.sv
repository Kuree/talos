// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe +yes=5a | FileCheck %s

// A system function that finds no value, or a $cast that fails, does not
// modify its destination (IEEE 1800-2023 6.24.2, 7.9.4, 21.3.4.3, 21.6). An
// associative array or queue element that the destination names is not created.

module top;
  typedef enum logic [3:0] {A = 1, B = 2} name;
  typedef struct packed {
    name high;
    logic [3:0] low;
  } pair;
  pair table_[string], queue[$];
  logic [7:0] number[int], text[string];
  int found, none[int], key[string];
  string form;
  initial begin
    // CHECK: cast 0 0 0 0
    found = $cast(table_["k"].high, 9);
    $write("cast %0d %0d ", found, table_.num());
    found = $cast(queue[0].high, 9);
    $display("%0d %0d", found, queue.size());
    // CHECK-NEXT: cast 1 1 2x 1 1 1x
    found = $cast(table_["k"].high, 2);
    $write("cast %0d %0d %h ", found, table_.num(), table_["k"]);
    found = $cast(queue[0].high, 1);
    $display("%0d %0d %h", found, queue.size(), queue[0]);
    // CHECK-NEXT: plusarg 0 0 0 0
    found = $value$plusargs("no=%h", number[3]);
    $write("plusarg %0d %0d ", found, number.num());
    found = $value$plusargs("no=%h", number[3][3:0]);
    $display("%0d %0d", found, number.num());
    // CHECK-NEXT: plusarg 1 1 5a 1 2 xa
    found = $value$plusargs("yes=%h", number[3]);
    $write("plusarg %0d %0d %h ", found, number.num(), number[3]);
    found = $value$plusargs("yes=%h", number[4][3:0]);
    $display("%0d %0d %h", found, number.num(), number[4]);
    // CHECK-NEXT: form 0 0 1 1 5a
    form = "no=%h";
    found = $value$plusargs(form, text["n"]);
    $write("form %0d %0d ", found, text.num());
    form = "yes=%h";
    found = $value$plusargs(form, text["y"]);
    $display("%0d %0d %h", found, text.num(), text["y"]);
    // CHECK-NEXT: scan 0 1 1 2 x6
    found = $sscanf("q", "%h", text["s"][3:0]);
    $write("scan %0d %0d ", found, text.num());
    found = $sscanf("6", "%h", text["s"][3:0]);
    $display("%0d %0d %h", found, text.num(), text["s"]);
    // CHECK-NEXT: first 0 0
    found = none.first(key["z"]);
    $display("first %0d %0d", found, key.num());
    $finish(0);
  end
endmodule
