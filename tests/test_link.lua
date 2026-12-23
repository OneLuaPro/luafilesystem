#!/usr/bin/env lua5.1

-- Tests of lfs.link and lfs.symlinkattributes. Run it in a directory where
-- files can be created. On Windows, symbolic links need administrator rights or
-- the developer mode, otherwise some tests are skipped.

local lfs = require"lfs"
local is_windows = package.config:sub(1,1) == "\\"
local sep = is_windows and "\\" or "/"
local base = lfs.currentdir()..sep.."lfs_link_test"
local content = "hello world"

local function p (...)
  return table.concat({base, ...}, sep)
end

-- os.remove does not remove links to directories on Windows
local function remove (path)
  return os.remove(path) or lfs.rmdir(path)
end

local function clean ()
  for _, name in ipairs{"link", "link2", "junction", "file", "dir",
                        "sub"..sep.."link", "sub"..sep.."deep", "sub"} do
    remove(p(name))
  end
  lfs.rmdir(base)
end

-- Returns true or the reason why no symbolic links are possible here.
local function symlink (old, new)
  local ok, err, code = lfs.link(old, new, true)
  if ok then return true end
  assert(is_windows and err == "Operation not permitted", err)
  assert(type(code) == "number")
  return false, "no right to create symbolic links"
end

local passed, failed, skipped = 0, 0, 0

-- A test returns the reason if it cannot run here.
local function test (name, body)
  clean()                       -- left over from an interrupted run
  assert(lfs.mkdir(base))
  assert(lfs.mkdir(p("dir")))
  assert(lfs.mkdir(p("sub")))
  assert(lfs.mkdir(p("sub", "deep")))
  local file = assert(io.open(p("file"), "wb"))
  file:write(content)
  file:close()
  local ok, reason = pcall(body)
  clean()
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
end

local function check_link (path, target, mode)
  assert(lfs.symlinkattributes(path, "mode") == "link")
  local found = lfs.symlinkattributes(path, "target")
  assert(found == target, tostring(found))
  local attr = assert(lfs.symlinkattributes(path))
  assert(attr.mode == "link")
  assert(attr.target == target, tostring(attr.target))
  local real = lfs.attributes(path, "mode")
  assert(real == mode, "attributes: "..tostring(real))
end

test("link to a file", function ()
  local ok, reason = symlink("file", p("link"))
  if not ok then return reason end
  check_link(p("link"), "file", "file")
  local size = lfs.attributes(p("link"), "size")
  assert(size == #content, "size "..tostring(size))
  assert(symlink(p("file"), p("link2")))
  check_link(p("link2"), p("file"), "file")
end)

test("link to a directory", function ()
  local ok, reason = symlink(p("dir"), p("link"))
  if not ok then return reason end
  check_link(p("link"), p("dir"), "directory")
end)

test("relative link to a directory", function ()
  local ok, reason = symlink("deep", p("sub", "link"))
  if not ok then return reason end
  check_link(p("sub", "link"), "deep", "directory")
  lfs.dir(p("sub", "link"))     -- raises an error if it is no directory
end)

test("link to a missing file", function ()
  local ok, reason = symlink("nothing", p("link"))
  if not ok then return reason end
  check_link(p("link"), "nothing", nil)
end)

test("junction", function ()
  if not is_windows then return "Windows only" end
  os.execute(('mklink /J "%s" "%s" >nul'):format(p("junction"), p("dir")))
  check_link(p("junction"), p("dir"), "directory")
end)

test("files and directories are no links", function ()
  for name, mode in pairs{file = "file", dir = "directory"} do
    local attr = assert(lfs.symlinkattributes(p(name)))
    assert(attr.mode == mode)
    assert(attr.target == nil)
    local target, err, code = lfs.symlinkattributes(p(name), "target")
    assert(target == nil)
    assert(err == "could not obtain link target: Invalid argument", err)
    assert(type(code) == "number")
  end
end)

test("missing file", function ()
  lfs.attributes(p("file"))
  local attr, err, code = lfs.symlinkattributes(p("nope"))
  assert(attr == nil)
  assert(err:find("No such file or directory", 1, true), err)
  assert(code == 2)
  local target
  target, err, code = lfs.symlinkattributes(p("nope"), "target")
  assert(target == nil)
  assert(err:find("No such file or directory", 1, true), err)
  assert(code == 2)
end)

test("link tells the reason of an error", function ()
  local ok, err, code = lfs.link(p("nope"), p("link"))
  assert(not ok)
  assert(err == "No such file or directory", err)
  assert(code == 2)
  ok, err, code = lfs.link(p("file"), p("dir"))
  assert(not ok)
  assert(err == "File exists", err)
  assert(type(code) == "number")
  assert(lfs.link(p("file"), p("link")))
  assert(lfs.symlinkattributes(p("link"), "mode") == "file")
end)

print(("%d passed, %d failed, %d skipped"):format(passed, failed, skipped))
os.exit(failed == 0 and 0 or 1)
