"""Compile only extracted persistence code with injected boundaries, never the host.

Usage: python scripts/test_app_save_failure.py --compiler /path/to/g++ --scratch DIR
DIR must be a new, absent path outside the repository. No downloads or live config.
"""
import argparse
import os
from pathlib import Path
import subprocess


def function(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler", required=True)
    parser.add_argument("--scratch", required=True)
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    scratch = Path(args.scratch).resolve()
    if scratch == repo or repo in scratch.parents:
        raise SystemExit("Scratch must be outside the repository")
    scratch.mkdir(parents=False, exist_ok=False)
    http = (repo / "src/confighttp.cpp").read_text(encoding="utf-8")
    helper = function(http, "app_save::result refresh_client_apps_cache(")
    writer = function((repo / "src/file_handler.cpp").read_text(encoding="utf-8"),
                      "int write_file(").replace("std::ofstream", "FakeStream")
    process = (repo / "src/process.cpp").read_text(encoding="utf-8")
    refresh = function(process, "bool refresh(")
    start = refresh.index("#ifdef _WIN32")
    end = refresh.index("#endif", start) + len("#endif")
    refresh = refresh[:start] + refresh[end:]
    code = r'''
#include <string>
#include <string_view>
#include <sstream>
#include <stdexcept>
#include <iostream>
#include <optional>
#include "app_save_result.h"
#define BOOST_LOG(x) std::ostringstream{}
int write_mode=0, refresh_mode=0, writes=0, refreshes=0;
bool serialized=false;
namespace nlohmann { struct json {std::string dump(int){serialized=true; return "{}";}}; }
namespace config {struct {std::string file_apps="never-opened";} stream;}
namespace file_handler {int write_file(const char*,const std::string&){
 ++writes; if(write_mode==2) throw std::runtime_error("private detail");
 return write_mode==1 ? -1 : 0;}}
namespace proc {bool refresh(const std::string&,bool terminate){
 if(terminate) throw std::runtime_error("unexpected termination");
 ++refreshes; if(refresh_mode==2) throw std::runtime_error("private detail");
 return refresh_mode==0;}}
void sort_apps_by_name(nlohmann::json&) {}
''' + helper + r'''
int stream_mode=0;
struct FakeStream {
 bool failed=false;
 FakeStream(const char*) {}
 bool is_open(){return stream_mode!=1;}
 FakeStream& operator<<(std::string_view){if(stream_mode==2) failed=true; return *this;}
 void flush(){if(stream_mode==3) failed=true;}
 bool good(){return !failed;}
 void close(){if(stream_mode==4) failed=true;}
 bool fail(){return failed;}
};
namespace checked_writer {
''' + writer + r'''
}
namespace process_boundary {
int accepted=0, present=1, running=0, updates=0, replacements=0;
namespace proc {
struct proc_t {
 void terminate(bool,bool){throw std::runtime_error("unexpected terminate");}
 int running(){return process_boundary::running;}
 int release_apps(){return 0;}
 int release_env(){return 0;}
 void update_apps(int,int){++updates;}
 proc_t& operator=(proc_t&&){++replacements; return *this;}
};
std::optional<proc_t> parse(const std::string&,bool* loaded){
 *loaded=accepted; if(!present) return {}; return std::optional<proc_t>{std::in_place};
}
proc_t proc;
''' + refresh + r'''
}
}
int main(){
 int cases=0;
 for(int w=0; w<3; ++w) for(int r=0; r<3; ++r){
  write_mode=w; refresh_mode=r; writes=refreshes=0; serialized=false;
  nlohmann::json data;
  auto result=refresh_client_apps_cache(data,false);
  auto expected=w ? app_save::result::write_failed :
    (r ? app_save::result::refresh_failed : app_save::result::success);
  if(result!=expected || writes!=1 || refreshes!=(w ? 0 : 1) || !serialized) return 1;
  if(result!=app_save::result::success &&
     std::string(app_save::error_message(result)).find("private detail")!=std::string::npos) return 2;
  ++cases;
 }
 for(int a=0; a<2; ++a) for(int running=0; running<2; ++running){
  using namespace process_boundary;
  accepted=a; process_boundary::running=running; updates=replacements=0;
  if(process_boundary::proc::refresh("never-opened",false)!=bool(a)) return 4;
  if(updates!=running || replacements!=(running ? 0 : 1)) return 5;
  ++cases;
 }
 process_boundary::present=0;
 if(process_boundary::proc::refresh("never-opened",false)) return 6;
 ++cases;
 for(int m=0; m<5; ++m){
  stream_mode=m;
  if(checked_writer::write_file("never-opened","data")!=(m ? -1 : 0)) return 3;
  ++cases;
 }
 std::cout << cases << " injected persistence cases passed\n";
}
'''
    cpp = scratch / "persistence.cpp"
    cpp.write_text(code, encoding="utf-8")
    binary = scratch / ("persistence.exe" if os.name == "nt" else "persistence")
    compiler = Path(args.compiler).resolve()
    env = dict(os.environ)
    env["PATH"] = str(compiler.parent) + os.pathsep + env.get("PATH", "")
    subprocess.run([str(compiler), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-iquote", str(repo / "src"), str(cpp), "-o", str(binary)],
                   cwd=scratch, env=env, check=True, timeout=60)
    subprocess.run([str(binary)], cwd=scratch, env=env, check=True, timeout=10)
    # Wiring checks supplement the executable cases; they are not HTTP tests.
    for signature in ("void saveApp(", "void purgeAutoSyncedApps("):
        body = function(http, signature)
        assert "save_result != app_save::result::success" in body, signature
        assert "server_error_internal_server_error" in body, signature
    print("2 HTTP caller source-wiring checks passed (not endpoint execution)")
    parse = function(process, "std::optional<proc::proc_t> parse(")
    assert "*apps_loaded = false;" in parse
    assert "*apps_loaded = migration_write_ok;" in parse
    assert parse.count("migrate(tree, file_name, &migration_write_ok)") == 2
    print("Parser outcome source-wiring checks passed (full parser not executed)")


if __name__ == "__main__":
    main()
