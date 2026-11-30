// RUN: %talos -O3 --vpi=off --compile-threads=1 --dump-ir-after=talos-sim-forward-copy-processes --dump-ir-path=%t.mlir %s -o %t.dump
// RUN: FileCheck %s --check-prefix=IR < %t.mlir
// RUN: %talos -O3 --vpi=off %s -o %t.native && %t.native | FileCheck %s
// RUN: %talos -O3 --vpi=off --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A wait and a read of the copied bits must project through the unpacked
// array element before selecting the packed slice. Each five-bit word has
// padding in the array's storage layout.
module top;
  logic [4:0] words[3:1];
  wire [2:0] picked = words[2][3:1];
  int wakes;
  always @(picked) if ($time) wakes++;
  initial begin
    words[3] = '1;
    words[2] = '0;
    words[1] = '1;
    #1 words[3] = '0;
    #1 words[2] = 5'b10110;
    #1 words[1] = '0;
    #1 $display("picked=%b wakes=%0d", picked, wakes);
    $finish;
  end
endmodule

// IR: %[[WORD:.*]] = simulation.ref.subelement {{.*}}{{\[\[1\]\]}}
// IR-NEXT: %[[BITS:.*]] = simulation.ref.extract %[[WORD]] from 1
// IR-NEXT: simulation.suspend.change %[[BITS]]
// CHECK: picked=011 wakes=1
