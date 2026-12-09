// RUN: %split-file %s %t
// RUN: %talos -O3 --vpi=off --dump-ir-after=talos-sim-prepare-design --dump-ir-path=%t.private %t/passive.sv -o %t.dump
// RUN: FileCheck %s --check-prefix=STORAGE < %t.private
// RUN: %talos -O3 --vpi=off %t/passive.sv -o %t.native && %t.native | FileCheck %s --check-prefix=VALUE
// RUN: %talos -O3 --vpi=off --execution-tier=bytecode %t/passive.sv -o %t.bc && %t.bc | FileCheck %s --check-prefix=VALUE
// RUN: %talos -O3 --vpi=full %t/passive.sv -o %t.vpi && %t.vpi | FileCheck %s --check-prefix=VALUE
// RUN: %talos -O3 --vpi=off %t/resolved.sv -o %t.resolved && %t.resolved | FileCheck %s --check-prefix=RESOLVED

// IEEE 1800-2023 23.2.2.3 and 4.9.6. The connected typed input is a net.
// A static variable reads its undriven value before port propagation.
// STORAGE: simulation.storage.decl {{.*}}hierarchy "top.u.p" {{.*}}simulation.initially_undriven
// VALUE: before=zzzz sampled=1
// RESOLVED: conflict=x
// RESOLVED-NEXT: released=1

//--- passive.sv
typedef struct packed { logic [1:0] tag; logic [1:0] bits; } word_t;
typedef struct { logic tag; word_t payload; } record_t;
module leaf(input word_t p, input word_t words[2], input record_t record, input logic idx, input logic clk);
  logic [3:0] before_drive = p;
  initial begin
    @(posedge clk);
    #1 $display("before=%b sampled=%b", before_drive, p.bits[idx]);
  end
  assert property (@(posedge clk) p.bits[idx] && words[idx].bits[idx] && record.payload.bits[idx])
    else $fatal(1, "sampled input value");
endmodule
module top;
  word_t data = 4'b0010;
  bit index = 1, clk = 0;
  word_t words[2] = '{'0, 4'b0010};
  record_t packet = '{1'b0, 4'b0010};
  leaf u(data, words, packet, index, clk);
  initial begin #5 clk = 1; #2 $finish; end
endmodule

//--- resolved.sv
module leaf(input logic p, input logic enable);
  assign p = enable ? 1'b0 : 1'bz;
endmodule
module top;
  wire n = 1'b1;
  logic enable = 1;
  leaf u(n, enable);
  initial begin
    #1 $display("conflict=%b", n);
    enable = 0;
    #1 $display("released=%b", n);
  end
endmodule
