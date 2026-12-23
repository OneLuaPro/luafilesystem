#!/usr/bin/env lua5.1

-- Tests of lfs.lock, lfs.unlock and lfs.setmode. Run it in a directory where
-- files can be created.

local lfs = require"lfs"
local is_windows = package.config:sub(1,1) == "\\"
local path = "lfs_lock_test.tmp"

local function read_all (name)
  local file = assert(io.open(name, "rb"))
  local content = file:read("*a")
  file:close()
  return content
end

local passed, failed, skipped = 0, 0, 0

-- A test returns the reason if it cannot run here.
local function test (name, body)
  local file = assert(io.open(path, "w+b"))
  file:write("0123456789")
  file:flush()
  local ok, reason = pcall(body, file)
  if io.type(file) == "file" then file:close() end
  os.remove(path)
  local result = "ok"
  if not ok then
    failed = failed + 1
    result = "FAILED: "..tostring(reason)
  elseif reason then
    skipped = skipped + 1
    result = "skipped: "..reason
  else
    passed = passed + 1
  end
  print(name..": "..result)
  io.stdout:flush()
end

test("lock and unlock the whole file", function (file)
  assert(lfs.lock(file, "w"))
  assert(lfs.unlock(file))
  assert(lfs.lock(file, "r"))
  assert(lfs.unlock(file))
end)

test("lock and unlock a part of the file", function (file)
  assert(lfs.lock(file, "w", 2, 3))
  assert(lfs.unlock(file, 2, 3))
end)

test("a locked part is locked for others", function (file)
  -- fcntl locks belong to the process, a second handle does not see them
  if not is_windows then return "Windows only" end
  local other = assert(io.open(path, "r+b"))
  assert(lfs.lock(file, "w", 2, 3))
  local ok, err = lfs.lock(other, "w", 4, 3)
  local free = lfs.lock(other, "w", 5, 3)
  if free then lfs.unlock(other, 5, 3) end
  assert(lfs.unlock(file, 2, 3))
  local again = lfs.lock(other, "w", 4, 3)
  if again then lfs.unlock(other, 4, 3) end
  other:close()
  assert(ok == nil, "locked twice")
  assert(err == "Permission denied", err)
  assert(free, "other part is locked, too")
  assert(again, "still locked after unlock")
end)

test("lock with wrong arguments", function (file)
  assert(not pcall(lfs.lock, file, "x"))
  assert(not pcall(lfs.lock, path, "w"))
  file:close()
  local ok, err = pcall(lfs.lock, file, "w")
  assert(not ok and err:find("closed file"), err)
  ok, err = pcall(lfs.unlock, file)
  assert(not ok and err:find("closed file"), err)
end)

test("setmode changes the line ends", function (file)
  file:close()
  local text = assert(io.open(path, "w"))
  assert(text:write("a\n"))
  text:flush()
  assert(lfs.setmode(text, "binary"))
  assert(text:write("b\n"))
  text:flush()
  local ok, mode = lfs.setmode(text, "text")
  assert(ok and mode == "binary", mode)
  assert(text:write("c\n"))
  text:close()
  local content = read_all(path)
  assert(content == (is_windows and "a\r\nb\nc\r\n" or "a\nb\nc\n"),
         ("%q"):format(content))
end)

test("setmode of the standard output", function ()
  io.stdout:flush()
  local ok, mode = lfs.setmode(io.stdout, "binary")
  assert(ok)
  local _, now = lfs.setmode(io.stdout, mode or "text")
  assert(now == "binary", now)
end)

test("setmode of a pipe", function ()
  local ok, pipe = pcall(io.popen, "echo x")
  if not ok then return "no io.popen" end
  local result, err = lfs.setmode(pipe, "binary")
  local line = pipe:read("*a")
  pipe:close()
  assert(result, err)
  assert(line == (is_windows and "x\r\n" or "x\n"), ("%q"):format(line))
end)

print(("%d passed, %d failed, %d skipped"):format(passed, failed, skipped))
os.exit(failed == 0 and 0 or 1)
