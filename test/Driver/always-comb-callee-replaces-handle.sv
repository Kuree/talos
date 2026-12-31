// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// Calling a function that changes a link adds no property to always_comb.
class Node;
  int value, index, spare;
  Node next;
  struct {
    Node node;
    int tag;
  } pair;
  function void clear();
    next = null;
  endfunction
  virtual function void reset();
  endfunction
endclass

class Derived extends Node;
  virtual function void reset();
    this.next = null;
  endfunction
endclass

module top;
  Node source, table_[2];
  Derived root[8];
  int y[8];

  function automatic void clear(Node node);
    node.next = null;
  endfunction
  function automatic void clearNested(Node node);
    if (node != null)
      clear(node);
  endfunction
  function automatic void setNull(output Node node);
    node = null;
  endfunction
  function automatic void clearByOutput(Node node);
    setNull(node.next);
  endfunction
  function automatic void clearPair(Node node);
    node.pair.node = null;
  endfunction
  function automatic void clearIndex(Node node);
    node.index = 0;
  endfunction
  function automatic void setSpare(Node node);
    node.spare = 1;
  endfunction


  `define READ(INDEX, CLEAR) \
    always_comb begin \
      y[INDEX] = 0; \
      if (root[INDEX] != null) begin \
        root[INDEX].next = source; \
        if (source != null) \
          y[INDEX] = root[INDEX].next.value; \
        CLEAR; \
      end \
    end

  `READ(0, clear(root[0]))
  `READ(1, clearNested(root[1]))
  `READ(2, root[2].clear())
  `READ(3, root[3].reset())
  `READ(4, clearByOutput(root[4]))
  // The object stays selected.
  `READ(5, setSpare(root[5]))

  always_comb begin
    y[6] = 0;
    if (root[6] != null) begin
      root[6].pair.node = source;
      if (source != null)
        y[6] = root[6].pair.node.value;
      clearPair(root[6]);
    end
  end

  always_comb begin
    y[7] = 0;
    if (root[7] != null && source != null) begin
      root[7].index = 1;
      y[7] = table_[root[7].index].value;
      clearIndex(root[7]);
    end
  end

  initial begin
    automatic Node first = new;
    table_[0] = new;
    table_[1] = first;
    foreach (root[i])
      root[i] = new;
    #1 source = first;
    #1 first.value = 7;
    // CHECK: 0 0 0 0 0 0 0 0
    #1 $display("%0d %0d %0d %0d %0d %0d %0d %0d", y[0], y[1], y[2], y[3], y[4],
                y[5], y[6], y[7]);
    first.value = 8;
    // CHECK-NEXT: 0 0 0 0 0 0 0 0
    #1 $display("%0d %0d %0d %0d %0d %0d %0d %0d", y[0], y[1], y[2], y[3], y[4],
                y[5], y[6], y[7]);
    $finish(0);
  end
endmodule
