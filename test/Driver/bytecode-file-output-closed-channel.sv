// RUN: talos -O0 --execution-tier=bytecode --vpi=off %s -o %t.exe
// RUN: %t.exe +out=%t | FileCheck %s

// IEEE 1800-2023 21.3.1, 21.3.2: an $fstrobe or $fmonitor writes to the files
// its descriptor names at the call. $fclose cancels its output to the closed
// file, also when $fopen reuses the channel for another file before the end of
// the time step; the other channels of a multichannel descriptor stay active.
// A new value of the descriptor's variable does not move a running $fmonitor.
module top;
  int a = 1, b = 10, fd, fd2, m1, m2, m3;
  string out;

  task automatic dump(string name);
    string line;
    int file = $fopen({out, name}, "r");
    $display("%s:", name);
    while ($fgets(line, file)) $write("  %s", line);
    $fclose(file);
  endtask

  initial begin
    void'($value$plusargs("out=%s", out));
    fd = $fopen({out, ".s1"}, "w");
    $fstrobe(fd, "cancelled");
    $fclose(fd);
    fd2 = $fopen({out, ".s2"}, "w");
    $fstrobe(fd2, "strobe");
    #1 $fclose(fd2);

    fd = $fopen({out, ".r1"}, "w");
    $fmonitor(fd, "a=%0d", a);
    fd = $fopen({out, ".r2"}, "w");
    $fmonitor(fd, "b=%0d", b);
    fd2 = fd;
    #1 a = 2; b = 20;
    #1 fd = 0; a = 3;
    #1 $fclose(fd2); b = 30;
    fd2 = $fopen({out, ".r3"}, "w");
    #1 b = 40;
    #1 $fclose(fd2);

    m1 = $fopen({out, ".m1"});
    m2 = $fopen({out, ".m2"});
    $fmonitor(m1 | m2, "both a=%0d", a);
    #1 a = 4; $fstrobe(m1 | m2, "strobe"); $fclose(m1);
    m3 = $fopen({out, ".m3"});
    #1 a = 5;
    #1 $fclose(m2); a = 6;
    #1 $fclose(m3); $fflush;
    dump(".s1"); dump(".s2"); dump(".r1"); dump(".r2"); dump(".r3");
    dump(".m1"); dump(".m2"); dump(".m3");
    $finish;
  end
endmodule

// CHECK: .s1:
// CHECK-NEXT: .s2:
// CHECK-NEXT: strobe
// CHECK-NEXT: .r1:
// CHECK-NEXT: a=1
// CHECK-NEXT: a=2
// CHECK-NEXT: a=3
// CHECK-NEXT: a=4
// CHECK-NEXT: a=5
// CHECK-NEXT: a=6
// CHECK-NEXT: .r2:
// CHECK-NEXT: b=10
// CHECK-NEXT: b=20
// CHECK-NEXT: .r3:
// CHECK-NEXT: .m1:
// CHECK-NEXT: both a=3
// CHECK-NEXT: .m2:
// CHECK-NEXT: both a=3
// CHECK-DAG: both a=4
// CHECK-DAG: strobe
// CHECK: both a=5
// CHECK-NEXT: .m3:
// CHECK-NOT: {{.}}
