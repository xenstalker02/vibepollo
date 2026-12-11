"""Offline executable checks of production persistence and response fragments.

Uses cached nlohmann JSON and an in-memory response sink. No host initialization,
authentication, sockets, real parser, or live configuration access.
"""
import argparse
import os
from pathlib import Path
import subprocess

from test_app_save_failure import function


def main():
    cli = argparse.ArgumentParser()
    cli.add_argument('--compiler', required=True)
    cli.add_argument('--scratch', required=True)
    args = cli.parse_args()
    repo = Path(__file__).resolve().parents[1]
    scratch = Path(args.scratch).resolve()
    if scratch == repo or repo in scratch.parents:
        raise SystemExit('Scratch must be outside repository')
    scratch.mkdir(parents=False, exist_ok=False)
    source = (repo / 'src/confighttp.cpp').read_text(encoding='utf-8')
    helper = function(source, 'app_save::result refresh_client_apps_cache(')
    fragments = []
    for signature, name in [('void saveApp(', 'save'),
                            ('void purgeAutoSyncedApps(', 'purge')]:
        body = function(source, signature)
        start = body.index('const auto save_result =')
        end = body.index('} catch (std::exception &e)', start)
        fragments.append('void ' + name + '(Sink* response, nlohmann::json file_tree) {\n'
                         'nlohmann::json output_tree;\n' + body[start:end] + '\n}')
    code = r'''
#include <nlohmann/json.hpp>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <map>
#include "app_save_result.h"
#define BOOST_LOG(x) std::ostringstream{}
int write_mode, refresh_mode, writes, refreshes;
namespace config { struct {std::string file_apps="never-opened";} stream; }
namespace file_handler {int write_file(const char*,const std::string& data) {
 ++writes;
 if(nlohmann::json::parse(data).at("apps").size()!=1) throw std::logic_error("bad fixture");
 if(write_mode==2) throw std::runtime_error("SECRET sentinel");
 return write_mode ? -1 : 0;
}}
namespace proc {bool refresh(const std::string&,bool terminate) {
 if(terminate) throw std::logic_error("unexpected termination");
 ++refreshes;
 if(refresh_mode==2) throw std::runtime_error("SECRET sentinel");
 return refresh_mode==0;
}}
void sort_apps_by_name(nlohmann::json&) {}
namespace confighttp {
''' + helper.replace('bool sort_by_name)', 'bool sort_by_name = false)') + r'''
}
namespace SimpleWeb {enum class StatusCode {server_error_internal_server_error=500};}
struct Sink {
 int count=0, status=0; std::string body;
 void write(SimpleWeb::StatusCode code,const std::string& data,
            const std::map<std::string,std::string>& headers) {
  if(headers.at("Content-Type")!="application/json") throw std::logic_error("content type");
  ++count; status=static_cast<int>(code); body=data;
 }
};
void send_response(Sink* response,const nlohmann::json& data) {
 ++response->count; response->status=200; response->body=data.dump();
}
''' + '\n'.join(fragments) + r'''
int main() {
 int cases=0;
 for(auto handler : {save,purge}) for(int w=0;w<3;++w) for(int r=0;r<3;++r) {
  write_mode=w; refresh_mode=r; writes=refreshes=0; Sink sink;
  handler(&sink,{{"apps",nlohmann::json::array({{{"name","fixture"}}})}});
  const bool ok=w==0 && r==0;
  auto body=nlohmann::json::parse(sink.body);
  if(sink.count!=1 || sink.status!=(ok?200:500) || writes!=1 || refreshes!=(w?0:1)) return 1;
  if(body.at("status").get<bool>()!=ok || body.contains("error")==ok) return 2;
  if(sink.body.find("SECRET")!=std::string::npos) return 3;
  if(!ok) {
   auto error=body.at("error").get<std::string>();
   if(error.find("Check the saved file before retrying.")==std::string::npos) return 4;
   if(!w && error.find("reload or migration failed")==std::string::npos) return 5;
  } else if(body!=nlohmann::json{{"status",true}}) return 6;
  ++cases;
 }
 std::cout<<cases<<" production-fragment response cases passed (not authenticated endpoint tests)\n";
}
'''
    cpp = scratch / 'responses.cpp'
    cpp.write_text(code, encoding='utf-8')
    binary = scratch / ('responses.exe' if os.name == 'nt' else 'responses')
    compiler = Path(args.compiler).resolve()
    env = dict(os.environ)
    env['PATH'] = str(compiler.parent) + os.pathsep + env.get('PATH', '')
    subprocess.run([str(compiler), '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-iquote', str(repo / 'src'), str(cpp), '-o', str(binary)],
                   cwd=scratch, env=env, check=True, timeout=60)
    subprocess.run([str(binary)], cwd=scratch, env=env, check=True, timeout=10)


if __name__ == '__main__':
    main()
