// RUN: %talos -O3 -emit-sim %s -o %t.mlir
// RUN: FileCheck %s --check-prefix=SIM < %t.mlir
// RUN: %talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s --check-prefix=OUT
// RUN: %talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s --check-prefix=OUT

// SIM: simulation.func private @{{.*}} attributes {{{.*}}simulation.persistent_monitor{{.*}}}
// SIM: simulation.monitor.changed {{.*}} : i1, i1, {{.*}}!simulation.logic<1>, !simulation.logic<1>
// SIM: simulation.suspend.observe {{.*}} : !simulation.observer<i1>, i1{{$}}

// OUT: !000000000000000000000000000000000000000000000000000000000000000000 00000000000000000000000000000000000000000000000000000000000000000
// OUT-NEXT: !000000000000000000000000000000000000000000000000000000000000000010 00000000000000000000000000000000000000000000000000000000000000000
// OUT-NEXT: !000000000000000000000000000000000000000000000000000000000000000011 00000000000000000000000000000000000000000000000000000000000000000
// OUT-NEXT: !000000000000000000000000000000000000000000000000000000000000000011 000000000000000000000000000000000000000000000000000000000000000x0
// OUT-NEXT: !000000000000000000000000000000000000000000000000000000000000000011 000000000000000000000000000000000000000000000000000000000000000z0
// OUT-NEXT: !000000000000000000000000000000000000000000000000000000000000000011 000000000000000000000000000000000000000000000000000000000000000z1
// OUT-NOT: !

module top;
  bit [64:0] bx;
  logic [64:0] lx;

  function automatic bit tick(bit v);
    $write("!");
    return v;
  endfunction

  initial begin
    bx = '0;
    lx = '0;
    $monitor("%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b %b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b%b",
             tick(bx[0]),
             bx[0], bx[1], bx[2], bx[3], bx[4], bx[5], bx[6], bx[7],
             bx[8], bx[9], bx[10], bx[11], bx[12], bx[13], bx[14], bx[15],
             bx[16], bx[17], bx[18], bx[19], bx[20], bx[21], bx[22], bx[23],
             bx[24], bx[25], bx[26], bx[27], bx[28], bx[29], bx[30], bx[31],
             bx[32], bx[33], bx[34], bx[35], bx[36], bx[37], bx[38], bx[39],
             bx[40], bx[41], bx[42], bx[43], bx[44], bx[45], bx[46], bx[47],
             bx[48], bx[49], bx[50], bx[51], bx[52], bx[53], bx[54], bx[55],
             bx[56], bx[57], bx[58], bx[59], bx[60], bx[61], bx[62], bx[63],
             bx[64],
             lx[0], lx[1], lx[2], lx[3], lx[4], lx[5], lx[6], lx[7],
             lx[8], lx[9], lx[10], lx[11], lx[12], lx[13], lx[14], lx[15],
             lx[16], lx[17], lx[18], lx[19], lx[20], lx[21], lx[22], lx[23],
             lx[24], lx[25], lx[26], lx[27], lx[28], lx[29], lx[30], lx[31],
             lx[32], lx[33], lx[34], lx[35], lx[36], lx[37], lx[38], lx[39],
             lx[40], lx[41], lx[42], lx[43], lx[44], lx[45], lx[46], lx[47],
             lx[48], lx[49], lx[50], lx[51], lx[52], lx[53], lx[54], lx[55],
             lx[56], lx[57], lx[58], lx[59], lx[60], lx[61], lx[62], lx[63],
             lx[64]);
    #1 bx[63] = 1'b1;
    #1 bx[64] = 1'b1;
    #1 lx[63] = 1'bx;
    #1 lx[63] = 1'bz;
    #1 lx[64] = 1'b1;
    #1 lx[64] = 1'b1;
    #1 $finish;
  end
endmodule
