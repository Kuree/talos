// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// always_comb is sensitive to the longest static prefix of what it, or a
// function it calls, reads (IEEE 1800-2023 9.2.2.2.1, 11.5.3). That holds for
// a net of an interface that a virtual interface selects (25.9) too: a change
// of another part of the net does not run the process.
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
    // CHECK: other part: 0 0 1 1, 0000 0000 0000 0080
    i.drive.c[7] = 1; step("other part");
    // CHECK: part b: 0 1 1 1, 0000 0003 0000 0383
    i.drive.b = 3; step("part b");
    // CHECK: part c: 1 0 1 1, 0001 0003 0000 0381
    i.drive.c[1] = 1; step("part c");
    // CHECK: other instance: 0 0 1 1, 0001 0003 0000 0381
    j.drive.c[7] = 1; step("other instance");
    // CHECK: handle: 1 1 1 1, 0000 0000 0000 0080
    v = j; step("handle");
    // CHECK: part a: 1 1 1 1, 0018 0060 0000 6080
    j.drive.a = 6; step("part a");
    $finish(0);
  end
endmodule
