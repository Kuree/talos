// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t +OUT=%t.data | FileCheck %s

// IEEE 1800-2023 21.3.1, 21.3.7: $fopen returns 0 for a file that it cannot
// open, and $ferror describes that error for it. A later open that works
// clears the error.
module ferror_failed_open;
  int fd, code;
  string text, path;
  bit [639:0] packed_text;
  initial begin
    code = $ferror(0, text);
    $display("before %0d '%s'", code, text);
    fd = $fopen("/no-such-directory/file", "r");
    code = $ferror(fd, text);
    $display("read %0d %0d %0d", fd, code != 0, text.len() > 0);
    code = $ferror(fd, packed_text);
    $display("packed %0d %0d", code != 0, packed_text != 0);
    fd = $fopen("/no-such-directory/file");
    code = $ferror(fd, text);
    $display("mcd %0d %0d %0d", fd, code != 0, text.len() > 0);
    void'($value$plusargs("OUT=%s", path));
    fd = $fopen(path, "w");
    code = $ferror(0, text);
    $display("after %0d %0d '%s'", fd != 0, code, text);
    $fclose(fd);
  end
endmodule

// CHECK: before 0 ''
// CHECK: read 0 1 1
// CHECK: packed 1 1
// CHECK: mcd 0 1 1
// CHECK: after 1 0 ''
