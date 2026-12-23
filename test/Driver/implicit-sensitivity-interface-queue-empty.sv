// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A process with implicit sensitivity reads a whole queue, dynamic array or
// associative array of an interface through a virtual interface, also when it
// was empty before and in a function that the process calls (IEEE 1800-2023
// 9.2.2.2.1, 9.4.2.2, 25.9).

typedef int ints[$];
typedef struct {
  int list[$];
  int id;
} record;

interface bus;
  int list[$];
  int sized[];
  int keyed[string];
  int nested[$][$];
  int pair[2][$];
  record held;
endinterface

module top;
  bus first(), second();
  virtual bus source;
  int y[12], direct;

  function automatic int total(int list[$]);
    foreach (list[i]) total += list[i];
  endfunction
  function automatic int totalOf(virtual bus from);
    if (from != null) foreach (from.list[i]) totalOf += from.list[i];
  endfunction

  always_comb begin
    y[0] = 0;
    if (source != null) foreach (source.list[i]) y[0] += source.list[i];
  end
  always_latch begin
    y[1] = 0;
    if (source != null) foreach (source.sized[i]) y[1] += source.sized[i];
  end
  always_comb begin
    y[2] = 0;
    if (source != null) foreach (source.keyed[i]) y[2] += source.keyed[i];
  end
  always_comb begin
    y[3] = 0;
    if (source != null) foreach (source.nested[i, j]) y[3] += source.nested[i][j];
  end
  always_comb begin
    y[4] = 0;
    if (source != null) foreach (source.pair[i, j]) y[4] += source.pair[i][j];
  end
  always_comb begin
    automatic ints copy;
    y[5] = 0;
    if (source != null) begin
      copy = source.held.list;
      y[5] = copy.sum();
    end
  end
  always_comb y[6] = source == null ? 0 : source.list.sum();
  always_comb y[7] = source == null ? 0 : total(source.list);
  always_comb y[8] = totalOf(source);
  always_comb begin
    y[9] = 0;
    if (source != null && 2 inside {source.list}) y[9] = 2;
    if (source != null && 7 inside {source.list}) y[9] = 7;
  end
  always @* begin
    y[10] = 0;
    if (source != null) foreach (source.list[i]) y[10] += source.list[i];
  end
  always @* begin
    y[11] = 0;
    if (source != null && source.nested.size() > 0)
      y[11] = source.nested[0].size() > 0 ? source.nested[0][0] : 0;
  end

  task show;
    #1 foreach (y[i]) $write("%0d ", y[i]);
    $display;
  endtask

  initial begin
    source = first;
    first.nested.push_back('{});
    // CHECK: 0 0 0 0 0 0 0 0 0 0 0 0
    show;
    first.list.push_back(2);
    first.sized = '{2};
    first.keyed["a"] = 2;
    first.nested[0].push_back(2);
    first.pair[1].push_back(2);
    first.held.list.push_back(2);
    // CHECK-NEXT: 2 2 2 2 2 2 2 2 2 2 2 2
    show;
    void'(first.list.pop_front());
    first.sized.delete();
    first.keyed.delete();
    void'(first.nested[0].pop_front());
    first.pair[1].delete();
    void'(first.held.list.pop_front());
    // CHECK-NEXT: 0 0 0 0 0 0 0 0 0 0 0 0
    show;
    first.list.push_back(2);
    first.sized = '{2};
    first.keyed["a"] = 2;
    first.nested[0].push_back(2);
    first.pair[1].push_back(2);
    first.held.list.push_back(2);
    // CHECK-NEXT: 2 2 2 2 2 2 2 2 2 2 2 2
    show;
    first.list[0] = 7;
    first.sized[0] = 7;
    first.keyed["a"] = 7;
    first.nested[0][0] = 7;
    first.pair[1][0] = 7;
    first.held.list[0] = 7;
    // CHECK-NEXT: 7 7 7 7 7 7 7 7 7 7 7 7
    show;
    source = second;
    // CHECK-NEXT: 0 0 0 0 0 0 0 0 0 0 0 0
    show;
    $finish(0);
  end
endmodule
