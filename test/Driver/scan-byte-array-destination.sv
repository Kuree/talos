// RUN: talos -O0 --vpi=off %s -o %t
// RUN: %t +OUT=%t.data 2> %t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=WARN < %t.err
// RUN: not --status=2 %t +OUT=%t.data +dynamic_c 2>&1 \
// RUN:   | FileCheck %s --check-prefix=DYNAMIC
// RUN: not --status=2 %t +OUT=%t.data +dynamic_d 2>&1 \
// RUN:   | FileCheck %s --check-prefix=DYNAMIC-D

// IEEE 1800-2023 21.3.4.3 (lrm-2023.txt:44284-44285): %s may read into an
// unpacked array of byte. The text is assigned by the string literal rules of
// 5.9 (lrm-2023.txt:4679): left justified, from the left bound to the right
// bound, so a short word is padded with zeros and a long one loses its tail.
// A dynamic array or queue takes the size of the word, except that a bounded
// queue keeps only its first bound + 1 characters and warns that it discarded
// the rest (7.10.5, lrm-2023.txt:10788-10791); $swrite and $sformat into a
// bounded queue follow the same rule. %c into a string takes the character.
// The integer specifiers, %c and %d included, shall not be used with an
// unpacked aggregate (lrm-2023.txt:44174-44178): a dynamic format reports it
// at run time. scan-integer-specifier-destination-invalid.sv covers the
// static formats.

module scan_byte_array_destination;
  byte fixed[4];
  byte narrow[0:1];
  byte descending[3:0];
  byte dynamic[];
  byte queue[$];
  byte bounded[$:1];
  string word;
  string format = "%s %s";
  string character_format = "%c";
  string decimal_format = "%d";
  string path;
  int fd, n;
  initial begin
    if (!$value$plusargs("OUT=%s", path))
      $fatal(1, "missing +OUT");
    fd = $fopen(path, "w");
    $fwrite(fd, "abc defgh");
    $fclose(fd);
    fd = $fopen(path, "r");
    n = $fscanf(fd, "%s", fixed);
    $display("fixed=%0d,%0d,%0d,%0d n=%0d", fixed[0], fixed[1], fixed[2],
             fixed[3], n);
    n = $fscanf(fd, "%s", narrow);
    $display("narrow=%0d,%0d n=%0d", narrow[0], narrow[1], n);
    $fclose(fd);
    n = $sscanf("wxyz", "%s", fixed);
    $display("exact=%0d,%0d,%0d,%0d n=%0d", fixed[0], fixed[1], fixed[2],
             fixed[3], n);
    n = $sscanf("hi", "%s", descending);
    $display("descending=%0d,%0d,%0d,%0d n=%0d", descending[3],
             descending[2], descending[1], descending[0], n);
    n = $sscanf("hello", "%s", dynamic);
    $display("dynamic=%s size=%0d n=%0d", dynamic, dynamic.size(), n);
    n = $sscanf("queue", "%s", queue);
    $display("queue=%s size=%0d n=%0d", queue, queue.size(), n);
    n = $sscanf("abc", "%s", bounded);
    $display("bounded=%0d,%0d size=%0d n=%0d", bounded[0], bounded[1],
             bounded.size(), n);
    n = $sscanf("xy uvw", format, fixed, dynamic);
    $display("format=%0d,%0d,%0d,%0d %s size=%0d n=%0d", fixed[0], fixed[1],
             fixed[2], fixed[3], dynamic, dynamic.size(), n);
    n = $sscanf("ab cdef", format, queue, bounded);
    $display("format=%s size=%0d %s size=%0d n=%0d", queue, queue.size(),
             bounded, bounded.size(), n);
    n = $sscanf("word", "%s", word);
    $display("string=%s n=%0d", word, n);
    n = $sscanf("c", "%c", word);
    $display("character=%s n=%0d", word, n);
    $swrite(bounded, "%s", "xyz");
    $display("swrite=%0d,%0d size=%0d", bounded[0], bounded[1],
             bounded.size());
    $sformat(bounded, "%0d", 456);
    $display("sformat=%s size=%0d", bounded, bounded.size());
    $sformat(bounded, "%0d", 7);
    $display("fits=%s size=%0d", bounded, bounded.size());
    if ($test$plusargs("dynamic_c"))
      n = $sscanf("c", character_format, fixed);
    if ($test$plusargs("dynamic_d"))
      n = $sscanf("7", decimal_format, dynamic);
  end
endmodule

// CHECK: fixed=97,98,99,0 n=1
// CHECK-NEXT: narrow=100,101 n=1
// CHECK-NEXT: exact=119,120,121,122 n=1
// CHECK-NEXT: descending=104,105,0,0 n=1
// CHECK-NEXT: dynamic=hello size=5 n=1
// CHECK-NEXT: queue=queue size=5 n=1
// CHECK-NEXT: bounded=97,98 size=2 n=1
// CHECK-NEXT: format=120,121,0,0 uvw size=3 n=2
// CHECK-NEXT: format=ab size=2 cd size=2 n=2
// CHECK-NEXT: string=word n=1
// CHECK-NEXT: character=c n=1
// CHECK-NEXT: swrite=120,121 size=2
// CHECK-NEXT: sformat=45 size=2
// CHECK-NEXT: fits=7 size=1

// The static "abc", the dynamic-format "cdef", $swrite "xyz" and $sformat
// "456" each discard bytes; the one-character $sformat fits.
// WARN-COUNT-4: WARNING: {{.*}}scan-byte-array-destination.sv:{{[0-9]+}}: bounded queue assignment discarded elements
// WARN-NOT: WARNING

// DYNAMIC: talos: dynamic $sscanf %c is incompatible with its destination
// DYNAMIC: error: simulation ended: invalid argument (status 2)

// DYNAMIC-D: talos: dynamic $sscanf %d is incompatible with its destination
// DYNAMIC-D: error: simulation ended: invalid argument (status 2)
