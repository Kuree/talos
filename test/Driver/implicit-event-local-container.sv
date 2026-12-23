// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// always @* waits for the queue, dynamic array or associative array that its
// statement copies to a variable of its own, and not for the copy, which no
// other process can change (IEEE 1800-2023 6.21, 9.4.2.2).

typedef int ints[$];
typedef struct {
  ints list;
  int offset;
} record;

interface bus;
  int list[$];
endinterface

class holder;
  int list[$];
endclass

module top;
  bus wires();
  virtual bus source = wires;
  holder object = new;
  int list[$], nested[$][$], keyed[int], y[9];
  record held;

  always @* begin
    automatic ints copy = list;
    y[0] = 0;
    foreach (copy[i]) y[0] += copy[i];
  end
  always @* begin
    automatic ints copy;
    copy = wires.list;
    y[1] = copy.size();
  end
  always @* begin
    automatic ints copy;
    copy = source.list;
    copy.push_back(1);
    y[2] = copy.size();
  end
  always @* begin
    automatic record copy;
    copy = held;
    y[3] = copy.list.size() + copy.offset;
  end
  always @* begin
    automatic ints copy[2];
    copy[1] = list;
    y[4] = copy[1].size();
  end
  always @* begin
    automatic ints copy[$];
    copy = nested;
    y[5] = 0;
    foreach (copy[i, j]) y[5] += copy[i][j];
  end
  always @* begin
    automatic ints copy;
    copy = object.list;
    y[6] = copy.size();
  end
  always @* begin
    automatic ints copy;
    copy = list;
    y[7] = 0;
    while (copy.size() > 0) y[7] += copy.pop_front();
  end
  always @* begin
    automatic int copy[int];
    copy = keyed;
    y[8] = copy.num();
  end

  task show;
    #1 foreach (y[i]) $write("%0d ", y[i]);
    $display;
  endtask

  initial begin
    #1 list.push_back(3);
    wires.list.push_back(3);
    held.list.push_back(3);
    nested.push_back('{3});
    object.list.push_back(3);
    keyed[3] = 3;
    // CHECK: 3 1 2 1 1 3 1 3 1
    show;
    list.push_back(4);
    wires.list.push_back(4);
    held.list.push_back(4);
    nested[0].push_back(4);
    object.list.push_back(4);
    keyed[4] = 4;
    // CHECK-NEXT: 7 2 3 2 2 7 2 7 2
    show;
    list.delete();
    wires.list.delete();
    held.list.delete();
    held.offset = 5;
    nested[0].delete();
    object.list.delete();
    keyed.delete();
    // CHECK-NEXT: 0 0 1 5 0 0 0 0 0
    show;
    $finish(0);
  end
endmodule
