// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 10.6.2: a released variable that no continuous assignment
// drives keeps the forced value until the next procedural assignment, also
// where always_comb or always_latch makes them. What such a block assigned
// during the force is overridden.

module child(input int in, output int out);
  always_comb out = in;
endmodule

module top;
  int data = 1, comb, latch, own, procedural, through_port;
  bit open = 1;
  always_comb comb = data;
  always_latch if (open) latch = data;
  always_comb own = data + 10;
  assign procedural = data;
  child unit(data, through_port);

  initial begin
    #1 force comb = 90; force latch = 91; force own = 92;
    force procedural = 94; force through_port = 95;
    #1 data = 2;
    #1 release comb; release latch; release own;
    release procedural; release through_port;
    // CHECK: held 90 91 92 continuous 2 2
    #1 $display("held %0d %0d %0d continuous %0d %0d", comb, latch, own,
                procedural, through_port);
    // CHECK-NEXT: next 3 3 13 continuous 3 3
    #1 data = 3;
    #1 $display("next %0d %0d %0d continuous %0d %0d", comb, latch, own,
                procedural, through_port);
    // The output of the instance itself is written by always_comb.
    // CHECK-NEXT: port 96 96
    force unit.out = 96;
    #1 release unit.out;
    #1 $display("port %0d %0d", unit.out, through_port);
  end
endmodule
