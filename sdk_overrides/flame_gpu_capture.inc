/* Diagnostics-only shader modules and scene-armed engine draw inputs. */
static void tb_flame_module(const u32* words, u32 count, VkShaderModule module)
{
#if TB_DEVELOPER_DIAGNOSTICS
    const char* dir=getenv("TB_FLAME_GPU_CAPTURE");
    static u32 saved;
    if (!dir || !*dir || saved>=512 || !words || count>262144) return;
    ++saved;
    u64 hash=14695981039346656037ull;
    const u8* bytes=(const u8*)words;
    for (u32 i=0;i<count*4u;++i) {hash^=bytes[i];hash*=1099511628211ull;}
    char path[4096];
    snprintf(path,sizeof path,"%s/module-%016llx.spv",dir,(unsigned long long)hash);
    FILE* f=fopen(path,"wb");
    if(f){fwrite(words,4,count,f);fclose(f);}
    snprintf(path,sizeof path,"%s/modules.jsonl",dir);
    f=fopen(path,"a");
    if(f){fprintf(f,"{\"module\":\"%llx\",\"hash\":\"%016llx\",\"words\":%u}\n",(unsigned long long)(uintptr_t)module,(unsigned long long)hash,count);fclose(f);}
#endif
}
static void tb_flame_draw(const void* vertices,u32 count,u32 stride,const u32* indices,u32 index_count,
                          u32 pipeline,u32 topology,VkShaderModule vs,VkShaderModule fs)
{
#if TB_DEVELOPER_DIAGNOSTICS
    const char* dir=getenv("TB_FLAME_GPU_CAPTURE");
    if(!dir || !*dir || (u64)count*stride>(8u<<20) || (u64)index_count*4>(8u<<20))return;
    char path[4096],label[49]={0};
    snprintf(path,sizeof path,"%s/request",dir);
    FILE*f=fopen(path,"r");if(!f)return;
    const int ok=fscanf(f,"%48s",label);fclose(f);if(ok!=1)return;
    for(const char*c=label;*c;++c)if(!((*c>='a'&&*c<='z')||(*c>='A'&&*c<='Z')||(*c>='0'&&*c<='9')||*c=='-'))return;
    static char previous[49];static u32 draw;
    if(strcmp(previous,label)){strcpy(previous,label);draw=0;}
    if(draw>=512)return;
    const u32 id=draw++;
    snprintf(path,sizeof path,"%s/%s/draw-%04u.vertices",dir,label,id);
    f=fopen(path,"wb");if(f){fwrite(vertices,stride,count,f);fclose(f);}
    if(indices&&index_count){snprintf(path,sizeof path,"%s/%s/draw-%04u.indices",dir,label,id);f=fopen(path,"wb");if(f){fwrite(indices,4,index_count,f);fclose(f);}}
    snprintf(path,sizeof path,"%s/%s/draws.jsonl",dir,label);
    f=fopen(path,"a");if(f){fprintf(f,"{\"draw\":%u,\"pipeline\":%u,\"topology\":%u,\"stride\":%u,\"vertices\":%u,\"indices\":%u,\"vs\":\"%llx\",\"fs\":\"%llx\"}\n",id,pipeline,topology,stride,count,index_count,(unsigned long long)(uintptr_t)vs,(unsigned long long)(uintptr_t)fs);fclose(f);}
#endif
}
