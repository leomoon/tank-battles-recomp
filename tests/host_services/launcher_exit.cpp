// Distinguish an actual Windows crash status from failure to create a process.
#include "launcher/platform.h"
#include <windows.h>
#include <string>
int main(int argc,char**argv)
{
    if(argc==2 && std::string(argv[1])=="--crash-code")ExitProcess(0xC0000374u);
    if(argc==2 && std::string(argv[1])=="--success")return 0;
    wchar_t name[32768];
    const DWORD length=GetModuleFileNameW(nullptr,name,32768);
    if(!length || length>=32768)return 1;
    const std::filesystem::path self(std::wstring(name,length));
    using tb::launcher::run_game;
    const auto directory=self.parent_path();
    if(run_game(self,{"--crash-code"},{},directory)!=0xC0000374LL)return 2;
    if(run_game(self,{"--success"},{},directory)!=0)return 3;
    if(run_game(directory/"missing-launcher-test.exe",{},{},directory)!=-1)return 4;
    return 0;
}
