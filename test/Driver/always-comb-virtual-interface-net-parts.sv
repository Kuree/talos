// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// Only rebinding v samples the net parts again.
interface bus;
  typedef struct packed { logic [3:0] a; bit [3:0] b; logic [7:0] c; } word;
  word drive = 0;
  wire word w;
  assign w = drive;
endinterface

module top;
  bus i(), j();
  virtual bus v = i;
  int direct, called, indexed, whole, position;
  int direct0, called0, indexed0, whole0;
  logic [15:0] q, r, s, t;

  function logic [7:0] part();
    return {v.w.a, v.w.b};
  endfunction

  always_comb begin q = {v.w.a, v.w.c[2:1]}; direct++; end
  always_comb begin r = part(); called++; end
  // A variable index leaves the whole net as the prefix.
  always_comb begin s = v.w[position + 4]; indexed++; end
  always_comb begin t = v.w.b ^ v.w; whole++; end

  task step(string what);
    direct0 = direct; called0 = called; indexed0 = indexed; whole0 = whole;
    #1 $display("%s: %0d %0d %0d %0d, %h %h %h %h", what, direct - direct0,
                called - called0, indexed - indexed0, whole - whole0, q, r, s, t);
  endtask

  initial begin
    #1;
    // CHECK: other part: 0 0 0 0, 0000 0000 0000 0000
    i.drive.c[7] = 1; step("other part");
    // CHECK-NEXT: part b: 0 0 0 0, 0000 0000 0000 0000
    i.drive.b = 3; step("part b");
    // CHECK-NEXT: part c: 0 0 0 0, 0000 0000 0000 0000
    i.drive.c[1] = 1; step("part c");
    // CHECK-NEXT: other instance: 0 0 0 0, 0000 0000 0000 0000
    j.drive.c[7] = 1; step("other instance");
    // CHECK-NEXT: handle: 1 1 1 1, 0000 0000 0000 0080
    v = j; step("handle");
    // CHECK-NEXT: part a: 0 0 0 0, 0000 0000 0000 0080
    j.drive.a = 6; step("part a");
    $finish(0);
  end
endmodule
