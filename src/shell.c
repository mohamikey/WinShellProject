#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <conio.h>

#define MAX_LINE 8192
#define MAX_ARGS 128
#define MAX_CMDS 16
#define MAX_TOKEN 2048

typedef struct { char *argv[MAX_ARGS]; int argc; char *infile; char *outfile; int append; } Command;
static volatile LONG g_running = 1;
static volatile DWORD g_active_group = 0;
#define HISTORY_SIZE 100
static char g_history[HISTORY_SIZE][MAX_LINE];
static int g_history_count = 0;
static int g_history_next = 0;

static BOOL WINAPI ctrl_handler(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        DWORD group = g_active_group;
        if (group) GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, group);
        InterlockedExchange(&g_running, 0);
        return TRUE;
    }
    return FALSE;
}

static char *dupstr(const char *s) { size_t n=strlen(s)+1; char *p=(char*)malloc(n); if(p) memcpy(p,s,n); return p; }
static void free_commands(Command *cmds, int n) {
    for(int i=0;i<n;i++){ for(int j=0;j<cmds[i].argc;j++) free(cmds[i].argv[j]); free(cmds[i].infile); free(cmds[i].outfile); }
}
static void expand_vars(const char *src, char *dst, size_t cap) {
    size_t o=0;
    for(size_t i=0; src[i] && o+1<cap;) {
        if(src[i]=='%') {
            size_t j=i+1; while(src[j] && src[j]!='%') j++;
            if(src[j]=='%' && j>i+1) { char name[256]; size_t n=j-i-1; if(n>255)n=255; memcpy(name,src+i+1,n); name[n]=0; DWORD need=GetEnvironmentVariableA(name,NULL,0); if(need && need<cap-o){ GetEnvironmentVariableA(name,dst+o,(DWORD)(cap-o)); o+=strlen(dst+o); } i=j+1; continue; }
        }
        if(src[i]=='$' && (isalpha((unsigned char)src[i+1]) || src[i+1]=='_')) {
            size_t j=i+1; while(isalnum((unsigned char)src[j])||src[j]=='_')j++;
            char name[256]; size_t n=j-i-1; if(n>255)n=255; memcpy(name,src+i+1,n); name[n]=0;
            DWORD need=GetEnvironmentVariableA(name,NULL,0); if(need && need<cap-o){ GetEnvironmentVariableA(name,dst+o,(DWORD)(cap-o)); o+=strlen(dst+o); } i=j; continue;
        }
        dst[o++]=src[i++];
    }
    dst[o]=0;
}

/* Lexer: supports single/double quotes, backslash escapes, |, <, >, >>. */
static int parse_line(const char *line, Command *cmds, int *count) {
    memset(cmds,0,sizeof(Command)*MAX_CMDS); *count=1; int ci=0; char token[MAX_TOKEN]; size_t t=0; int quote=0;
    for(size_t i=0;;i++) {
        char c=line[i];
        if(quote==0 && (c=='\0'||isspace((unsigned char)c)||c=='|'||c=='<'||c=='>')) {
            if(t){ token[t]=0; char expanded[MAX_TOKEN*2]; expand_vars(token,expanded,sizeof(expanded)); if(cmds[ci].argc>=MAX_ARGS-1)return 0; cmds[ci].argv[cmds[ci].argc++]=dupstr(expanded); t=0; }
            if(c=='\0') break;
            if(c=='|'){ if(cmds[ci].argc==0 || ci>=MAX_CMDS-1)return 0; ci++; (*count)++; }
            else if(c=='<'||c=='>') {
                int append=(c=='>' && line[i+1]=='>'); if(append)i++;
                while(isspace((unsigned char)line[i+1]))i++;
                char f[MAX_TOKEN]; size_t k=0; int q=0;
                for(i++;line[i];i++){ char x=line[i]; if(q){if(x==q)q=0;else if(k<MAX_TOKEN-1)f[k++]=x;} else if(x=='\''||x=='"')q=x; else if(isspace((unsigned char)x)||x=='|'||x=='<'||x=='>'){i--;break;} else if(k<MAX_TOKEN-1)f[k++]=x; }
                f[k]=0; if(!k)return 0;
                char ef[MAX_TOKEN*2]; expand_vars(f,ef,sizeof(ef));
                if(c=='<'){free(cmds[ci].infile);cmds[ci].infile=dupstr(ef);} else {free(cmds[ci].outfile);cmds[ci].outfile=dupstr(ef);cmds[ci].append=append;}
            }
            continue;
        }
        if(c=='\0') { if(quote)return 0; break; }
        if(c=='\\' && quote!= '\'') { if(line[i+1])c=line[++i]; }
        else if((c=='\''||c=='"')) { if(!quote)quote=c; else if(quote==c)quote=0; else if(t<MAX_TOKEN-1)token[t++]=c; continue; }
        if(t<MAX_TOKEN-1)token[t++]=c; else return 0;
    }
    for(int i=0;i<*count;i++) if(cmds[i].argc==0)return 0;
    return 1;
}

static void add_history(const char *line) {
    if (!line || !*line) return;
    if (g_history_count > 0) {
        int last = (g_history_next + HISTORY_SIZE - 1) % HISTORY_SIZE;
        if (strcmp(g_history[last], line) == 0) return;
    }
    strncpy(g_history[g_history_next], line, MAX_LINE - 1);
    g_history[g_history_next][MAX_LINE - 1] = 0;
    g_history_next = (g_history_next + 1) % HISTORY_SIZE;
    if (g_history_count < HISTORY_SIZE) g_history_count++;
}

static void show_history(void) {
    int start = (g_history_next - g_history_count + HISTORY_SIZE) % HISTORY_SIZE;
    for (int i = 0; i < g_history_count; i++) {
        int index = (start + i) % HISTORY_SIZE;
        printf("%3d  %s\n", i + 1, g_history[index]);
    }
}

static int read_interactive_line(char *line, size_t cap) {
    size_t len = 0;
    int history_offset = 0;
    char current[MAX_LINE] = "";
    if (cap == 0) return 0;
    line[0] = 0;
    for (;;) {
        int ch = _getch();
        if (ch == 13) { putchar('\n'); line[len] = 0; return 1; }
        if (ch == 3) { putchar('^'); putchar('C'); putchar('\n'); line[0] = 0; return 0; }
        if (ch == 8) {
            if (len) { len--; line[len] = 0; fputs("\b \b", stdout); }
            continue;
        }
        if (ch == 0 || ch == 224) {
            int key = _getch();
            if (key == 72 && g_history_count > 0 && history_offset < g_history_count) {
                if (history_offset == 0) { strncpy(current, line, sizeof(current) - 1); current[sizeof(current)-1] = 0; }
                history_offset++;
            } else if (key == 80 && history_offset > 0) history_offset--;
            else continue;
            while (len) { fputs("\b \b", stdout); len--; }
            const char *replacement = current;
            if (history_offset > 0) {
                int index = (g_history_next - history_offset + HISTORY_SIZE) % HISTORY_SIZE;
                replacement = g_history[index];
            }
            strncpy(line, replacement, cap - 1); line[cap - 1] = 0;
            len = strlen(line); fputs(line, stdout); continue;
        }
        if (isprint((unsigned char)ch) && len + 1 < cap) {
            line[len++] = (char)ch; line[len] = 0; putchar(ch); history_offset = 0;
        }
    }
}

static int run_line(const char *line);

static int builtin(Command *c, int parent) {
    char *name=c->argv[0];
    if(!_stricmp(name,"help")){ puts("Built-ins: help, exit, cd, pwd, echo, set, unset, cls, clear, history\nCMD commands: dir, copy, move, del, type, mkdir, rmdir, ren, findstr, etc.\nPrograms: ipconfig, ping, tasklist, taskkill, systeminfo, where, tree, etc.\nSupports pipelines (|), redirection (<, >, >>), variables (%NAME% or $NAME), command chaining (;), command substitution ($(command)), scripts (source file), and background (&).\nUse quotes for arguments containing spaces."); return 1; }
    if(!_stricmp(name,"exit")){ InterlockedExchange(&g_running,0); return 1; }
    if(!_stricmp(name,"cd")){ if(!parent){puts("cd must run as a standalone command.");return 1;} const char *p=c->argc>1?c->argv[1]:getenv("USERPROFILE"); if(!p||!SetCurrentDirectoryA(p)) printf("cd: cannot change directory (%lu)\n",GetLastError()); return 1; }
    if(!_stricmp(name,"pwd")){ char b[MAX_PATH]; if(GetCurrentDirectoryA(sizeof(b),b))puts(b); else printf("pwd: error %lu\n",GetLastError()); return 1; }
    if(!_stricmp(name,"echo")){ for(int i=1;i<c->argc;i++)printf("%s%s",i>1?" ":"",c->argv[i]); putchar('\n'); return 1; }
    if(!_stricmp(name,"set")){ if(c->argc==1){ LPCH env=GetEnvironmentStringsA(); if(env){for(LPCH p=env;*p;p+=strlen(p)+1)puts(p);FreeEnvironmentStringsA(env);} } else { char *eq=strchr(c->argv[1],'='); if(!eq)puts("Usage: set NAME=VALUE"); else {*eq=0;if(!SetEnvironmentVariableA(c->argv[1],eq+1))printf("set: error %lu\n",GetLastError());} } return 1; }
    if(!_stricmp(name,"unset")){ if(c->argc<2)puts("Usage: unset NAME"); else if(!SetEnvironmentVariableA(c->argv[1],NULL))printf("unset: error %lu\n",GetLastError()); return 1; }
    if(!_stricmp(name,"cls") || !_stricmp(name,"clear")){ system("cls"); return 1; }
    if(!_stricmp(name,"history")){ show_history(); return 1; }
    if(!_stricmp(name,"source") || !_stricmp(name,".") ) {
        if(c->argc < 2) { puts("Usage: source SCRIPT_FILE"); return 1; }
        FILE *fp = fopen(c->argv[1], "r");
        if(!fp) { perror("source"); return 1; }
        char script_line[MAX_LINE]; unsigned long line_no = 0;
        while(g_running && fgets(script_line, sizeof(script_line), fp)) {
            line_no++; size_t z = strlen(script_line);
            while(z && (script_line[z-1]=='\n' || script_line[z-1]=='\r')) script_line[--z]=0;
            if(!z || script_line[0]=='#') continue;
            printf("[script:%lu] %s\n", line_no, script_line); fflush(stdout);
            run_line(script_line);
        }
        fclose(fp); return 1;
    }
    if(!_stricmp(name,"mkdir") || !_stricmp(name,"md")) {
        if(c->argc < 2) puts("Usage: mkdir DIRECTORY");
        else for(int i=1;i<c->argc;i++) if(!CreateDirectoryA(c->argv[i],NULL)) printf("mkdir: cannot create '%s' (error %lu)\n",c->argv[i],GetLastError());
        return 1;
    }
    if(!_stricmp(name,"rmdir") || !_stricmp(name,"rd")) {
        if(c->argc < 2) puts("Usage: rmdir DIRECTORY");
        else for(int i=1;i<c->argc;i++) if(!RemoveDirectoryA(c->argv[i])) printf("rmdir: cannot remove '%s' (error %lu)\n",c->argv[i],GetLastError());
        return 1;
    }
    if(!_stricmp(name,"whoami")) { const char *u=getenv("USERNAME"); puts(u?u:"unknown"); return 1; }
    if(!_stricmp(name,"hostname")) { char b[256]; DWORD n=sizeof(b); if(GetComputerNameA(b,&n)) puts(b); else printf("hostname: error %lu\n",GetLastError()); return 1; }
    if(!_stricmp(name,"ver")) { OSVERSIONINFOA v; ZeroMemory(&v,sizeof(v)); v.dwOSVersionInfoSize=sizeof(v); if(GetVersionExA(&v)) printf("Windows version %lu.%lu (build %lu)\n",v.dwMajorVersion,v.dwMinorVersion,v.dwBuildNumber); else puts("Microsoft Windows"); return 1; }
    return 0;
}

static char *build_command_line(Command *c) {
    size_t cap=MAX_LINE*2; char *out=(char*)calloc(cap,1); if(!out)return NULL;
    for(int i=0;i<c->argc;i++){
        if(i)strcat(out," "); strcat(out,"\"");
        for(const char *p=c->argv[i];*p;p++){ if(*p=='"'||*p=='\\')strcat(out,"\\"); size_t n=strlen(out); out[n]=*p; out[n+1]=0; }
        strcat(out,"\"");
    }
    return out;
}
static HANDLE open_input(const char *path) { if(!path)return GetStdHandle(STD_INPUT_HANDLE); HANDLE h=CreateFileA(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL); if(h==INVALID_HANDLE_VALUE)printf("Input redirection failed: %s (%lu)\n",path,GetLastError()); return h; }
static HANDLE open_output(const char *path,int append) { if(!path)return GetStdHandle(STD_OUTPUT_HANDLE); HANDLE h=CreateFileA(path,GENERIC_WRITE,FILE_SHARE_READ,NULL,append?OPEN_ALWAYS:CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL); if(h==INVALID_HANDLE_VALUE){printf("Output redirection failed: %s (%lu)\n",path,GetLastError());return h;} if(append)SetFilePointer(h,0,NULL,FILE_END); return h; }

static char *build_cmd_fallback(Command *c) {
    char *args = build_command_line(c);
    if (!args) return NULL;
    size_t need = strlen(args) + 64;
    char *line = (char*)calloc(need, 1);
    if (line) snprintf(line, need, "cmd.exe /d /s /c \"%s\"", args);
    free(args);
    return line;
}

static int execute_pipeline(Command *cmds,int n,int background) {
    if(n==1 && !cmds[0].infile && !cmds[0].outfile && builtin(&cmds[0],1))return 0;
    HANDLE pipes[MAX_CMDS-1][2]; memset(pipes,0,sizeof(pipes));
    for(int i=0;i<n-1;i++){ SECURITY_ATTRIBUTES sa={sizeof(sa),NULL,TRUE}; if(!CreatePipe(&pipes[i][0],&pipes[i][1],&sa,0)){printf("pipe failed: %lu\n",GetLastError());return 1;} SetHandleInformation(pipes[i][0],HANDLE_FLAG_INHERIT,0); SetHandleInformation(pipes[i][1],HANDLE_FLAG_INHERIT,0); }
    PROCESS_INFORMATION pi[MAX_CMDS]; memset(pi,0,sizeof(pi)); int started=0;
    for(int i=0;i<n;i++){
        HANDLE in0=(i==0)?open_input(cmds[i].infile):pipes[i-1][0];
        HANDLE out0=(i==n-1)?open_output(cmds[i].outfile,cmds[i].append):pipes[i][1];
        if(in0==INVALID_HANDLE_VALUE||out0==INVALID_HANDLE_VALUE){ if(cmds[i].infile && in0!=INVALID_HANDLE_VALUE)CloseHandle(in0); if(cmds[i].outfile && out0!=INVALID_HANDLE_VALUE)CloseHandle(out0); break; }
        HANDLE in=GetStdHandle(STD_INPUT_HANDLE), out=GetStdHandle(STD_OUTPUT_HANDLE), err=GetStdHandle(STD_ERROR_HANDLE);
        if(in0!=in && !DuplicateHandle(GetCurrentProcess(),in0,GetCurrentProcess(),&in,0,TRUE,DUPLICATE_SAME_ACCESS)){puts("Cannot prepare stdin handle");break;}
        if(out0!=out && !DuplicateHandle(GetCurrentProcess(),out0,GetCurrentProcess(),&out,0,TRUE,DUPLICATE_SAME_ACCESS)){if(in!=in0 && in!=GetStdHandle(STD_INPUT_HANDLE))CloseHandle(in);puts("Cannot prepare stdout handle");break;}
        if(err && err!=INVALID_HANDLE_VALUE) { HANDLE ecopy; if(DuplicateHandle(GetCurrentProcess(),err,GetCurrentProcess(),&ecopy,0,TRUE,DUPLICATE_SAME_ACCESS))err=ecopy; }
        STARTUPINFOA si; ZeroMemory(&si,sizeof(si)); si.cb=sizeof(si); si.dwFlags=STARTF_USESTDHANDLES; si.hStdInput=in; si.hStdOutput=out; si.hStdError=err;
        char *cl=build_command_line(&cmds[i]); if(!cl){puts("Out of memory");break;}
        BOOL ok=CreateProcessA(NULL,cl,NULL,NULL,TRUE,CREATE_NEW_PROCESS_GROUP,NULL,NULL,&si,&pi[i]);
        if (!ok) {
            char *fallback = build_cmd_fallback(&cmds[i]);
            if (fallback) { ok = CreateProcessA(NULL,fallback,NULL,NULL,TRUE,CREATE_NEW_PROCESS_GROUP,NULL,NULL,&si,&pi[i]); free(fallback); }
        }
        free(cl);
        if(in!=in0 && in!=GetStdHandle(STD_INPUT_HANDLE))CloseHandle(in); if(out!=out0 && out!=GetStdHandle(STD_OUTPUT_HANDLE))CloseHandle(out); if(err!=GetStdHandle(STD_ERROR_HANDLE))CloseHandle(err);
        if(cmds[i].infile)CloseHandle(in0); if(cmds[i].outfile)CloseHandle(out0);
        if(!ok){printf("Cannot execute '%s' (Windows error %lu)\n",cmds[i].argv[0],GetLastError());break;} started++; g_active_group=pi[i].dwProcessId;
        if(i>0){CloseHandle(pipes[i-1][0]);pipes[i-1][0]=NULL;} if(i<n-1){CloseHandle(pipes[i][1]);pipes[i][1]=NULL;}
    }
    for(int i=0;i<n-1;i++){if(pipes[i][0])CloseHandle(pipes[i][0]);if(pipes[i][1])CloseHandle(pipes[i][1]);}
    if(!background){ for(int i=0;i<started;i++){WaitForSingleObject(pi[i].hProcess,INFINITE);CloseHandle(pi[i].hThread);CloseHandle(pi[i].hProcess);} g_active_group=0; }
    else { printf("[background] started %d process(es)\n",started); for(int i=0;i<started;i++){CloseHandle(pi[i].hThread);CloseHandle(pi[i].hProcess);} }
    return started==n?0:1;
}

static int append_char(char *dst, size_t cap, size_t *used, char c) {
    if (*used + 1 >= cap) return 0;
    dst[(*used)++] = c; dst[*used] = 0; return 1;
}

/* Execute $(...) in a child WinShell process and capture its standard output. */
static int capture_subcommand(const char *command, char *out, size_t cap) {
    char exe[MAX_PATH], tempDir[MAX_PATH], tempFile[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, exe, MAX_PATH);
    if (!n || n >= MAX_PATH || !GetTempPathA(MAX_PATH, tempDir) || !GetTempFileNameA(tempDir, "wsh", 0, tempFile)) return 0;
    HANDLE file = CreateFileA(tempFile, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (file == INVALID_HANDLE_VALUE) { DeleteFileA(tempFile); return 0; }
    char cmdline[ MAX_LINE * 2 ];
    /* Quote executable and command using Windows command-line escaping. */
    size_t k=0; cmdline[k++]='"';
    for(const char *q=exe; *q && k+4<sizeof(cmdline); ++q) { if(*q=='"' || *q=='\\') cmdline[k++]='\\'; cmdline[k++]=*q; }
    cmdline[k++]='"'; cmdline[k]=0;
    strncat(cmdline, " -c \"", sizeof(cmdline)-strlen(cmdline)-1);
    for(const char *q=command; *q && strlen(cmdline)+4<sizeof(cmdline); ++q) { if(*q=='"') strncat(cmdline,"\\",sizeof(cmdline)-strlen(cmdline)-1); char one[2]={*q,0}; strncat(cmdline,one,sizeof(cmdline)-strlen(cmdline)-1); }
    strncat(cmdline,"\"",sizeof(cmdline)-strlen(cmdline)-1);
    STARTUPINFOA si; PROCESS_INFORMATION pi; ZeroMemory(&si,sizeof(si)); ZeroMemory(&pi,sizeof(pi));
    si.cb=sizeof(si); si.dwFlags=STARTF_USESTDHANDLES; si.hStdInput=GetStdHandle(STD_INPUT_HANDLE); si.hStdOutput=file; si.hStdError=GetStdHandle(STD_ERROR_HANDLE);
    BOOL ok=CreateProcessA(NULL,cmdline,NULL,NULL,TRUE,CREATE_NO_WINDOW,NULL,NULL,&si,&pi);
    CloseHandle(file);
    if(!ok) { DeleteFileA(tempFile); return 0; }
    WaitForSingleObject(pi.hProcess,INFINITE); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    FILE *fp=fopen(tempFile,"rb"); DeleteFileA(tempFile); if(!fp)return 0;
    size_t used=0; int ch; while((ch=fgetc(fp))!=EOF && used+1<cap) out[used++]=(char)ch; fclose(fp); out[used]=0;
    while(used && (out[used-1]=='\n' || out[used-1]=='\r')) out[--used]=0;
    return 1;
}

static int expand_substitutions(const char *src, char *dst, size_t cap) {
    size_t used=0; dst[0]=0;
    for(size_t i=0; src[i];) {
        if(src[i]=='$' && src[i+1]=='(') {
            size_t start=i+2, j=start; int depth=1, quote=0;
            for(;src[j] && depth;j++) {
                if(quote) { if(src[j]==quote) quote=0; else if(src[j]=='\\' && src[j+1]) j++; }
                else if(src[j]=='\'' || src[j]=='"') quote=src[j];
                else if(src[j]=='(') depth++; else if(src[j]==')') depth--;
            }
            if(depth) return 0;
            size_t len=(j-1)-start; if(len>=MAX_LINE) return 0;
            char inner[MAX_LINE], captured[MAX_LINE]; memcpy(inner,src+start,len); inner[len]=0;
            if(!capture_subcommand(inner,captured,sizeof(captured))) return 0;
            for(size_t x=0;captured[x];x++) if(!append_char(dst,cap,&used,captured[x])) return 0;
            i=j; continue;
        }
        if(!append_char(dst,cap,&used,src[i++])) return 0;
    }
    return 1;
}

static int run_chain(const char *line) {
    char part[MAX_LINE]; size_t used=0; int quote=0, depth=0, rc=0; part[0]=0;
    for(size_t i=0;;i++) {
        char c=line[i];
        if(quote) { if(c==quote) quote=0; else if(c=='\\' && line[i+1]) { if(!append_char(part,sizeof(part),&used,c)) return 2; c=line[++i]; } }
        else if(c=='\'' || c=='"') quote=c;
        else if(c=='$' && line[i+1]=='(') depth++;
        else if(c==')' && depth>0) depth--;
        if((c==';' && !quote && depth==0) || c==0) {
            part[used]=0; size_t a=0; while(part[a] && isspace((unsigned char)part[a]))a++;
            size_t b=strlen(part); while(b>a && isspace((unsigned char)part[b-1]))part[--b]=0;
            if(b>a && g_running) rc=run_line(part);
            used=0; part[0]=0; if(c==0) break; continue;
        }
        if(!append_char(part,sizeof(part),&used,c)) return 2;
    }
    return rc;
}

static int run_line(const char *line) {
    char substituted[MAX_LINE];
    if(!expand_substitutions(line, substituted, sizeof(substituted))) { puts("Command substitution failed or exceeded the command limit."); return 2; }
    if(strchr(substituted, ';')) return run_chain(substituted);
    char copy[MAX_LINE]; strncpy(copy,substituted,sizeof(copy)-1);copy[sizeof(copy)-1]=0;
    size_t len=strlen(copy); while(len && isspace((unsigned char)copy[len-1]))copy[--len]=0;
    if (len) add_history(copy);
    int bg=0; if(len && copy[len-1]=='&'){bg=1;copy[--len]=0;}
    Command cmds[MAX_CMDS]; int n=0;
    if(!parse_line(copy,cmds,&n)){ if(*copy)puts("Syntax error: check quotes, pipes, redirection, or command length.");free_commands(cmds,n);return 2; }
    int rc=execute_pipeline(cmds,n,bg); free_commands(cmds,n); return rc;
}

int main(int argc,char **argv) {
    SetConsoleCtrlHandler(ctrl_handler,TRUE);
    if(argc>=2 && !strcmp(argv[1],"--server")) {
        char line[MAX_LINE]; setvbuf(stdout,NULL,_IONBF,0);
        while(g_running && fgets(line,sizeof(line),stdin)) {
            size_t z=strlen(line); while(z && (line[z-1]=='\n' || line[z-1]=='\r')) line[--z]=0;
            if(!strcmp(line,"__WINSHELL_SHUTDOWN__")) break;
            if(*line) { int rc=run_line(line); printf("\n[exit:%d]\n",rc); }
        }
        return 0;
    }
    if(argc>=3 && !strcmp(argv[1],"-c")){ char line[MAX_LINE]=""; for(int i=2;i<argc;i++){if(i>2)strcat(line," "); if(strlen(line)+strlen(argv[i])+2<sizeof(line))strcat(line,argv[i]);} return run_line(line); }
    puts("WinShell 1.0 - C Systems Programming Project"); puts("Type 'help' for commands. Type 'exit' to quit.");
    char line[MAX_LINE];
    while(g_running){ char cwd[MAX_PATH]; if(!GetCurrentDirectoryA(sizeof(cwd),cwd))strcpy(cwd,"?"); printf("WinShell:%s> ",cwd); fflush(stdout); if(!read_interactive_line(line,sizeof(line))) { if(!g_running) break; continue; } if(!line[0])continue; run_line(line); }
    puts("WinShell closed."); return 0;
}
