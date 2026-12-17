// RUN: talos -O0 --execution-tier=bytecode --vpi=off %s -o %t.exe
// RUN: %t.exe +out=%t.log | FileCheck %s --implicit-check-not=F1@2 --implicit-check-not=F2@1 --implicit-check-not=F2@3 --implicit-check-not=M@2 --implicit-check-not=M@3
// RUN: FileCheck %s --check-prefix=FILE --input-file=%t.log

// IEEE 1800-2023 21.3.2: any number of $fmonitor tasks are active at once,
// next to the one $monitor (21.2.3), each reporting when its own arguments
// change; $monitoroff silences only $monitor, and $fclose cancels the
// $fmonitor writing to the closed file.

// CHECK-DAG: F1@0 a=1
// CHECK-DAG: F2@0 b=10
// CHECK-DAG: M@0 a=1 b=10
// CHECK-DAG: F1@1 a=2
// CHECK-DAG: M@1 a=2 b=10
// CHECK-DAG: F2@2 b=20
// CHECK-DAG: F1@3 a=3
// CHECK-DAG: M@4 a=3 b=20
// FILE: FF@0 a=1
// FILE-NEXT: FF@1 a=2
// FILE-NOT: FF
module top;
  int a = 1, b = 10, fd;
  string out;
  initial begin
    if (!$value$plusargs("out=%s", out)) out = "fmonitor.log";
    fd = $fopen(out, "w");
    $fmonitor(32'h8000_0001, "F1@%0t a=%0d", $time, a);
    $fmonitor(32'h8000_0001, "F2@%0t b=%0d", $time, b);
    $fmonitor(fd, "FF@%0t a=%0d", $time, a);
    $monitor("M@%0t a=%0d b=%0d", $time, a, b);
    #1 a = 2;
    #1 $monitoroff;
    b = 20;
    #1 $fclose(fd);
    a = 3;
    #1 $monitoron;
    #1 $finish;
  end
endmodule
