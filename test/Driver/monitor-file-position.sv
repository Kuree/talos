// RUN: talos -O3 %s -o %t && %t +file=%t.dat | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc +file=%t.dat | FileCheck %s

// The first argument compares equal. The second advances the stream before
// the display, which still uses the first argument's sample (21.2.3).
module top;
  int fd, x;
  string path;
  function automatic int take(int offset);
    return $fgetc(fd) + offset;
  endfunction
  initial begin
    if (!$value$plusargs("file=%s", path))
      path = "input.dat";
    fd = $fopen(path, "w");
    $fwrite(fd, "ABCDEF");
    $fclose(fd);
    fd = $fopen(path, "r");
    $monitor("M %0d %c", $ftell(fd) - x, take(x));
    #1 x = 1;
    #1 x = 2;
    #1 $display("used %0d", $ftell(fd));
    $fclose(fd);
    $finish(0);
  end
endmodule

// CHECK: M 0 A
// CHECK-NEXT: M 0 C
// CHECK-NEXT: M 0 E
// CHECK-NEXT: used 3
