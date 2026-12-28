// RUN: talos --top=narrow -O0 --vpi=full %s -o %t.narrow
// RUN: %t.narrow | FileCheck %s --check-prefix=NARROW
// RUN: talos --top=wide -O3 --vpi=off -Wno-read-write %s -o %t.wide
// RUN: %t.wide | FileCheck %s --check-prefix=WIDE
// RUN: talos --top=memory -O3 --vpi=off --two-state %s -o %t.memory
// RUN: %t.memory | FileCheck %s --check-prefix=MEMORY

// A clocked block runs several times in one time step. Some of its activations
// call a service of the runtime, which their generated code leaves to the
// source process. The nonblocking assignments take effect in the order in which
// they were executed, so the last one wins (IEEE 1800-2023 4.6(b), 10.4.2).
module narrow;
  bit c, d, q;
  string text;
  always @(posedge c) begin
    q <= d;
    if (d) text = $sformatf("%0d", d);
  end
  initial begin
    #1 d = 0; c = 1;
    #0 c = 0; d = 1;
    #0 c = 1;
    // NARROW: {{^}}1 1
    #1 $display("%0d %s", q, text);
    c = 0;
    #1 d = 1; c = 1;
    #0 c = 0; d = 0;
    #0 c = 1;
    // NARROW-NEXT: {{^}}0 1
    #1 $display("%0d %s", q, text);
    $finish(0);
  end
endmodule

// A variable of more than 64 bits has storage of its own in generated code.
module wide;
  bit c;
  logic [7:0] d = 0;
  logic [64:0] q = 0;
  int count = 0;
  always @(posedge c) begin
    if (d == 3) count += $sscanf("12 7", "%d", count);
    q[28 +: 23] <= 23'({3{d}});
  end
  initial begin
    #1 d = 5; c = 1;
    #0 c = 0; d = 3;
    #0 c = 1;
    // WIDE: {{^}}00000303030000000
    #1 $display("%h", q);
    c = 0;
    #1 d = 3; c = 1;
    #0 c = 0; d = 5;
    #0 c = 1;
    // WIDE-NEXT: {{^}}00000505050000000
    #1 $display("%h", q);
    $finish(0);
  end
endmodule

// The source process does not write that storage without the runtime either.
module memory;
  bit c;
  bit [7:0] d = 0;
  bit [31:0] q[8] = '{default: 0};
  int count = 0;
  always @(posedge c) begin
    q[1] <= {4{d}};
    if (d == 3) count = $sscanf("12 7", "%d", count);
  end
  initial begin
    #1 d = 5; c = 1;
    #0 c = 0; d = 3;
    #0 c = 1;
    // MEMORY: {{^}}03030303
    #1 $display("%h", q[1]);
    c = 0;
    #1 d = 3; c = 1;
    #0 c = 0; d = 5;
    #0 c = 1;
    // MEMORY-NEXT: {{^}}05050505
    #1 $display("%h", q[1]);
    $finish(0);
  end
endmodule
