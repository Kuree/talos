// RUN: %split-file %s %t
// RUN: not talos -O0 %t/mos.sv -o %t/mos.o0 2>&1 | FileCheck %s --check-prefix=ERR
// RUN: not talos -O3 %t/mos.sv -o %t/mos.o3 2>&1 | FileCheck %s --check-prefix=ERR
// RUN: not talos -O3 --two-state %t/mos.sv -o %t/mos.two 2>&1 | FileCheck %s --check-prefix=ERR
// RUN: not talos -O3 --execution-tier=bytecode %t/mos.sv -o %t/mos.bc 2>&1 | FileCheck %s --check-prefix=ERR
// RUN: talos -O3 %t/net.sv -o %t/net.o3 && %t/net.o3 | FileCheck %s --check-prefix=NET
// RUN: talos -O3 --execution-tier=bytecode %t/net.sv -o %t/net.bc && %t/net.bc | FileCheck %s --check-prefix=NET

// Propagation delays on MOS switches and nets are evaluated at run time, not
// frozen at elaboration (IEEE 1800-2023 13.4.2, 28.16). An argumentless static
// function that writes its saved return value must be rejected on a MOS switch
// and executed on a net delay.

// ERR: error: MOS delay function writes shared variable 'setting'

//--- mos.sv
`timescale 1ns/1ns
module top;
  function static int setting();
    setting = setting + 1;
  endfunction
  bit drive;
  wire src = drive, y;
  nmos #(setting()) sw(y, src, 1'b1);
  initial begin
    #1 drive = 1;
    #5 $finish(0);
  end
endmodule

//--- net.sv
`timescale 1ns/1ns
module top;
  function static int setting();
    setting = setting + 1;
  endfunction
  bit src;
  wire #(setting()) y = src;
  initial begin
    #1 src = 1;
    #1 $display("t2 %b %0d", y, setting.setting);
    #2 $display("t4 %b %0d", y, setting.setting);
  end
  // NET: t2 0 2
  // NET-NEXT: t4 1 2
endmodule
