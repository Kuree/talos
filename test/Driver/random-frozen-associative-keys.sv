// RUN: talos --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// Omitted randomize() arguments are state. Empty string keys are valid and
// missing keys read the nonexistent-entry value (lrm-2023.txt:10189–10195,
// 10257–10262,36492–36497).
module top;
  class C;
    rand bit [7:0] x;
    rand bit [7:0] values[string];
    int read_kind;
    constraint pick {
      values["enable"] == 1;
      if (read_kind == 0) x == 3;
      else if (read_kind == 1) x == values[""];
      else x == values["missing"];
    }
  endclass

  C c = new;
  initial begin
    int solved;
    c.values["enable"] = 1;
    c.values[""] = 7;
    solved = c.randomize(x);
    $display("enabled=%0d x=%0d state=%0d", solved, c.x, c.values["enable"]);
    c.values["enable"] = 0;
    solved = c.randomize(x);
    $display("disabled=%0d x=%0d state=%0d", solved, c.x, c.values["enable"]);
    c.values["enable"] = 1;
    c.read_kind = 1;
    solved = c.randomize(x);
    $display("empty=%0d x=%0d", solved, c.x);
    c.read_kind = 2;
    solved = c.randomize(x);
    $display("missing=%0d x=%0d exists=%0d", solved, c.x, c.values.exists("missing"));
    $finish;
  end
endmodule

// CHECK: enabled=1 x=3 state=1
// CHECK-NEXT: disabled=0 x=3 state=0
// CHECK-NEXT: empty=1 x=7
// CHECK: missing=1 x=0 exists=0
