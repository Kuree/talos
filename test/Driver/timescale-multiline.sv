// RUN: talos %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s
// RUN: talos -O3 %s -o %t.native-o3
// RUN: %t.native-o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode-o3
// RUN: %t.bytecode-o3 | FileCheck %s

// IEEE 1800-2023 5.4 (comments) and 22.7 (`timescale). A compiler directive
// must be on one line (22.1), and block comments may separate its tokens.
/* lead */ `timescale /* after directive */ 1 /* before suffix */ s /* before slash */ / /* before precision */ 100 /* before precision suffix */ ms

module timescale_multiline;
  initial begin
    if ($timeunit != 0 || $timeprecision != -1)
      $fatal(1, "multiline timescale was not preserved");
    $display("TIMESCALE MULTILINE PASS");
  end
endmodule

// CHECK: TIMESCALE MULTILINE PASS
