// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// An always_comb watches the longest static prefix of each select that a
// function it calls reads, as it does for its own (IEEE 1800-2023 9.2.2.2.1,
// 11.5.3).

interface ifc;
  int m[4];
  function automatic int second();
    return m[2];
  endfunction
endinterface

module top;
  typedef struct packed {
    bit [3:0] high;
    bit [1:0][3:0] low;
  } packed_t;
  int arr[4], own[4], index;
  int queues[3][$];
  packed_t p;
  wire [7:0] w;
  reg [7:0] driven;
  assign w = driven;
  ifc i0 ();
  virtual ifc v = i0;
  int runs[9], last[9];

  function int element();
    return arr[2];
  endfunction
  function int nested();
    return element() + arr[3];
  endfunction
  function int whole();
    return arr[2] + arr.sum();
  endfunction
  function int dynamicIndex();
    return arr[index];
  endfunction
  function int packedPart();
    return p.low[1][2:1];
  endfunction
  function int netBit();
    return w[5];
  endfunction
  function int writesOther();
    own[1] = own[2];
    return own[1];
  endfunction
  function int queueElement();
    return queues[1][0];
  endfunction

  always_comb begin void'(element()); runs[0]++; end
  always_comb begin void'(nested()); runs[1]++; end
  always_comb begin void'(whole()); runs[2]++; end
  always_comb begin void'(dynamicIndex()); runs[3]++; end
  always_comb begin void'(packedPart()); runs[4]++; end
  always_comb begin void'(netBit()); runs[5]++; end
  always_comb begin void'(v.second()); runs[6]++; end
  always_comb begin void'(writesOther()); runs[7]++; end
  always_comb begin void'(queueElement()); runs[8]++; end

  task show(string change);
    #1 $write("%s:", change);
    foreach (runs[i])
      $write(" %0d", runs[i] - last[i]);
    $display;
    last = runs;
  endtask

  initial begin
    // CHECK: start: 1 1 1 1 1 1 1 1 1
    show("start");
    // CHECK-NEXT: arr[1]: 0 0 1 1 0 0 0 0 0
    arr[1] = 1; show("arr[1]");
    // CHECK-NEXT: arr[2]: 1 1 1 1 0 0 0 0 0
    arr[2] = 1; show("arr[2]");
    // CHECK-NEXT: arr[3]: 0 1 1 1 0 0 0 0 0
    arr[3] = 1; show("arr[3]");
    // CHECK-NEXT: low[0]: 0 0 0 0 0 0 0 0 0
    p.low[0] = 1; show("low[0]");
    // CHECK-NEXT: low[1][0]: 0 0 0 0 0 0 0 0 0
    p.low[1][0] = 1; show("low[1][0]");
    // CHECK-NEXT: low[1][1]: 0 0 0 0 1 0 0 0 0
    p.low[1][1] = 1; show("low[1][1]");
    // CHECK-NEXT: w[4]: 0 0 0 0 0 0 0 0 0
    driven[4] = 1; show("w[4]");
    // CHECK-NEXT: w[5]: 0 0 0 0 0 1 0 0 0
    driven[5] = 1; show("w[5]");
    // CHECK-NEXT: m[1]: 0 0 0 0 0 0 0 0 0
    i0.m[1] = 1; show("m[1]");
    // CHECK-NEXT: m[2]: 0 0 0 0 0 0 1 0 0
    i0.m[2] = 1; show("m[2]");
    // CHECK-NEXT: own[3]: 0 0 0 0 0 0 0 0 0
    own[3] = 1; show("own[3]");
    // CHECK-NEXT: own[2]: 0 0 0 0 0 0 0 1 0
    own[2] = 1; show("own[2]");
    // CHECK-NEXT: queues[0]: 0 0 0 0 0 0 0 0 0
    queues[0].push_back(1); show("queues[0]");
    // CHECK-NEXT: queues[1]: 0 0 0 0 0 0 0 0 1
    queues[1].push_back(1); show("queues[1]");
    // CHECK-NEXT: queues[1][0]: 0 0 0 0 0 0 0 0 1
    queues[1][0] = 2; show("queues[1][0]");
    $finish(0);
  end
endmodule
