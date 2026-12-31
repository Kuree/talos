// RUN: talos -O0 %s -o %t.o0 && %t.o0 +file=%t.dat | FileCheck %s
// RUN: talos -O3 %s -o %t && %t +file=%t.dat | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc +file=%t.dat | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg +file=%t.dat | FileCheck %s

// Reading a character reveals each evaluation. Neither an untaken branch nor
// equal selected values remove a sampled operand from the list (16.5.1, 21.2.3).
interface bus;
  int x, y;
endinterface

module top;
  bus a(), b();
  virtual bus v, w;
  int q[$] = '{1, 1};
  int i, fd;
  bit sel;
  string path;

  function automatic int get();
    if (sel) return $sampled(q[i]);
    return 0;
  endfunction

  initial begin
    if (!$value$plusargs("file=%s", path))
      path = "input.dat";
    fd = $fopen(path, "w");
    $fwrite(fd, "ABCDEFGHIJKLMN");
    $fclose(fd);
    fd = $fopen(path, "r");
    v = a;
    w = b;
    #1 $monitor("%0d %0d %0d %c", $time, get(),
                sel ? $sampled(v.x) + $sampled(w.y) : 0,
                $fgetc(fd));
    #1 b.x = 1;
    #1 i = 1;
    #1;
    #1 a.x = 1;
    #1;
    #1 v = b;
    #1;
    #1 a.x = 2;
    #1 b.x = 2;
    #1;
    #1 b.y = 1;
    #1;
    #1 $monitoroff;
    $fclose(fd);
    $finish(0);
  end
endmodule

// CHECK: 1 0 0 A
// CHECK-NEXT: 3 0 0 B
// CHECK-NEXT: 4 0 0 C
// CHECK-NEXT: 5 0 0 D
// CHECK-NEXT: 6 0 0 E
// CHECK-NEXT: 7 0 0 F
// CHECK-NEXT: 8 0 0 G
// CHECK-NEXT: 10 0 0 H
// CHECK-NEXT: 11 0 0 I
// CHECK-NEXT: 12 0 0 J
// CHECK-NEXT: 13 0 0 K
// CHECK-NOT: {{.}}
