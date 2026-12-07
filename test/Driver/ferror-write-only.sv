// RUN: talos -O1 %s -o %t
// RUN: %t +OUT=%t.data | FileCheck %s --match-full-lines

// IEEE 1800-2023 21.3.4.1 and 21.3.7 (lrm-2023.txt:44064-44079,
// 44486-44489). fgetc on a write-only descriptor reports an error. A
// successful operation clears it, and reaching the end of a readable file
// is distinct from a read error.
// The runtime unit test checks the exact host EBADF code and message. This
// driver test uses booleans because the numeric code and text are host data.
// CHECK: invalid=-1 error=1 message=1
// CHECK-NEXT: eof-inquiry=1 error=1 message=1
// CHECK-NEXT: write error=0 message=0
// CHECK-NEXT: read=75 error=0 message=0
// CHECK-NEXT: eof=-1 error=0 message=0
// CHECK-NEXT: separate=1:1:0:0
// CHECK-NEXT: display=0:0
// CHECK-NEXT: gets=3:42:0:0
// CHECK-NEXT: scan=1:42:0:0
// CHECK-NEXT: fread=1:52:0:0
// CHECK-NEXT: seek=0:0:0
// CHECK-NEXT: tell=0:0:0
// CHECK-NEXT: flush=0:0
// CHECK-NEXT: ungetc=0:81:0:0
// CHECK-NEXT: failures=8
// CHECK-NEXT: read-at-eof=0:-1 error=0 message=0

module top;
  int handle, other, character, code, count, result, failures;
  byte raw;
  string path, message, line;

  function automatic void fail_seek(int fd);
    int status = $fseek(fd, -1, 0);
    string description;
    int failure_code = $ferror(fd, description);
    if (status == -1 && failure_code != 0 && description.len() != 0)
      failures++;
  endfunction
  initial begin
    if (!$value$plusargs("OUT=%s", path))
      $fatal(0, "missing output path");
    handle = $fopen(path, "w");
    character = $fgetc(handle);
    code = $ferror(handle, message);
    $display("invalid=%0d error=%0d message=%0d", character, code != 0,
             message.len() != 0);
    // $feof is an inquiry (21.3.8, lrm-2023.txt:44490-44497).
    result = $feof(handle);
    code = $ferror(handle, message);
    $display("eof-inquiry=%0d error=%0d message=%0d", result, code != 0,
             message.len() != 0);
    $fwrite(handle, "K");
    code = $ferror(handle, message);
    $display("write error=%0d message=%0d", code, message.len());
    $fclose(handle);
    handle = $fopen(path, "r");
    character = $fgetc(handle);
    code = $ferror(handle, message);
    $display("read=%0d error=%0d message=%0d", character, code, message.len());
    character = $fgetc(handle);
    code = $ferror(handle, message);
    $display("eof=%0d error=%0d message=%0d", character, code, message.len());
    $fclose(handle);
    handle = $fopen(path, "w");
    other = $fopen({path, ".other"}, "w+");
    $fwrite(handle, "success first");
    character = $fgetc(handle);
    $fwrite(other, "42\n");
    code = $ferror(handle, message);
    $write("separate=%0d:%0d:", code != 0, message.len() != 0);
    code = $ferror(other, message);
    $display("%0d:%0d", code, message.len());
    $fdisplay(handle, "cleared");
    code = $ferror(handle, message);
    $display("display=%0d:%0d", code, message.len());
    $fclose(handle);

    void'($rewind(other));
    fail_seek(other);
    count = $fgets(line, other);
    code = $ferror(other, message);
    $display("gets=%0d:%0d:%0d:%0d", count, line.atoi(), code, message.len());
    void'($rewind(other));
    fail_seek(other);
    count = $fscanf(other, "%d", result);
    code = $ferror(other, message);
    $display("scan=%0d:%0d:%0d:%0d", count, result, code, message.len());
    void'($rewind(other));
    fail_seek(other);
    count = $fread(raw, other);
    code = $ferror(other, message);
    $display("fread=%0d:%0d:%0d:%0d", count, raw, code, message.len());
    fail_seek(other);
    result = $fseek(other, 0, 0);
    code = $ferror(other, message);
    $display("seek=%0d:%0d:%0d", result, code, message.len());
    fail_seek(other);
    result = $ftell(other);
    code = $ferror(other, message);
    $display("tell=%0d:%0d:%0d", result, code, message.len());
    fail_seek(other);
    $fflush(other);
    code = $ferror(other, message);
    $display("flush=%0d:%0d", code, message.len());
    fail_seek(other);
    result = $ungetc("Q", other);
    code = $ferror(other, message);
    character = $fgetc(other);
    $display("ungetc=%0d:%0d:%0d:%0d", result, character, code, message.len());
    fail_seek(other);
    $display("failures=%0d", failures);
    // Read all remaining bytes successfully before testing normal exhaustion
    // (21.3.4.2 and 21.3.4.3, lrm-2023.txt:44113-44119, 44315-44318).
    void'($rewind(other));
    count = $fgets(line, other);
    if (count != 3)
      $fatal(0, "line read did not reach the expected boundary");
    count = $fgets(line, other);
    result = $fscanf(other, "%d", character);
    code = $ferror(other, message);
    $display("read-at-eof=%0d:%0d error=%0d message=%0d", count, result,
             code, message.len());
    $fclose(other);
    $finish;
  end
endmodule
