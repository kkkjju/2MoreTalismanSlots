// SPDX-License-Identifier: GPL-3.0-or-later
// RC2: offline paths, optional GUI and safe staging. No game launch, save access or downloads.
using System.Diagnostics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

static partial class Prepare
{
#if SPIRITS
    static readonly bool isSpirit = true;
#else
    static readonly bool isSpirit = false;
#endif
    static string Art(string basePath)
    {
#if SPIRITS
        if (string.IsNullOrWhiteSpace(basePath)) return "";
        var path = Path.GetFullPath(basePath);
        foreach (var candidate in new[] { path, Path.Combine(path, "Assets","chr"),
                    Path.Combine(path, "spirits","Assets","chr"), Path.Combine(path,"Ready","spirits","Assets","chr") })
            if (Support.privateFiles.All(f=>File.Exists(Path.Combine(candidate,f)))) return candidate;
#endif
        return "";
    }
    static string FindArt()
    {
        if (!isSpirit) return "";
        foreach (var name in new[]{"Marika","spirits"})
        {
            var result=Art(Path.Combine(here,name));
            if (result.Length>0) return result;
        }
        return "";
    }
    static string CheckFile(string path, string expected, string fix)
    {
        Check(File.Exists(path) && (File.GetAttributes(path)&FileAttributes.ReparsePoint)==0,
            Path.GetFileName(path)+"\n"+fix);
        using var file=File.OpenRead(path);
        var actual=Convert.ToHexString(SHA256.HashData(file));
        Check(expected==null || actual==expected,Path.GetFileName(path)+"\n"+fix);
        return actual;
    }
    static bool Inside(string child,string parent)
    {
        var rel=Path.GetRelativePath(parent,child);
        return !Path.IsPathRooted(rel) && rel!=".." && !rel.StartsWith(@"..\",StringComparison.Ordinal);
    }
    static string GameError => T("지원되는 원본 Game 폴더와 버전을 확인해 주세요. Steam에서 설치 파일을 확인할 수 있습니다.",
        "Check the supported game version and the unmodified Game directory in Steam.");
    static string PackageError => T("설치 파일이 없거나 다릅니다. 같은 판의 ZIP 전체를 새 폴더에 풀어 주세요.",
        "Missing or changed setup files. Extract the full ZIP for this edition to an empty folder.");
    static string ArtError => T("마리카 외형 3개가 일치하는 기존 영체판의 spirits 또는 Assets\\chr 폴더가 필요합니다. 원본 플레이어 의상만으로는 준비할 수 없습니다.",
        "Select the existing spirits or Assets\\chr folder with the three matching Marika files. Player outfits alone cannot be used.");
    static string Localize(Exception ex)
    {
        string reason=ex.GetBaseException().Message;
        return T("설치를 중단했습니다. 게임을 실행하지 않았습니다.\n","Stopped. The game was not launched.\n")
            +reason+T("\n\nreadme.txt의 문제 해결 항목을 확인하세요.","\n\nSee Troubleshooting in readme.txt.");
    }
    static void Run(Plan plan,string game,string local,Action<string> phase)
    {
        phase(T("게임과 입력 파일을 확인하고 있습니다.","Checking the game and input files."));
        game=GameDiscovery.Normalize(game);
        Check(game.Length>0,GameError);
        Check(!Inside(here,game),T("게임 폴더 밖에서 준비해 주세요.","Extract outside the game directory."));
        Check(Process.GetProcessesByName("eldenring").Length==0,T("게임을 정상 종료한 후 다시 시도해 주세요.","Exit ELDEN RING normally and retry."));
        Check(!File.Exists(output),Invalid("Ready"));
        var proofName="Setup.inputs.sha256";
        var version=new StringBuilder();
        var inputs=new List<string>{"Data0.bhd"};
        if(isSpirit) inputs.AddRange(["Data3.bhd","DLC.bhd"]);
        foreach(var f in inputs)
            version.AppendLine(CheckFile(Path.Combine(game,f),null,GameError)+"  "+f);
        var reg=plan.entries.FirstOrDefault(x=>x.source=="regulation.bin");
        if(reg!=null)version.AppendLine(CheckFile(Path.Combine(game,reg.source),reg.original,GameError)+"  regulation.bin");
        CheckFile(Path.Combine(game,"oo2core_6_win64.dll"),plan.oodle,GameError);
        if(Directory.Exists(output))
        {
            Check((File.GetAttributes(output)&FileAttributes.ReparsePoint)==0,Invalid("Ready"));
            phase(T("기존 Ready를 검증하고 있습니다.","Verifying existing Ready files."));
            var proof=Path.Combine(output,proofName);
            Check(File.Exists(proof) && File.ReadAllText(proof)==version.ToString(),Invalid(proofName));
            Validate(plan,output,true);
            return;
        }
#if SPIRITS
        local=Art(local);
        Check(local.Length>0,ArtError);
        foreach(var x in plan.entries.Where(x=>Support.Private(x.name)))
            CheckFile(Path.Combine(local,Path.GetFileName(x.name)),x.expected,ArtError);
#endif
        foreach(var x in plan.payload)CheckFile(Input(plan,x.Key),x.Value,PackageError);
        Check(File.Exists(Path.Combine(here,"readme.txt")),PackageError);
        var libs=Path.Combine(here,"Libraries");
        foreach(var pair in plan.libs)CheckFile(Path.Combine(libs,pair.Key),pair.Value,PackageError);
        CheckFile(Path.Combine(libs,"EldenRingDictionary.txt"),plan.dictionary,PackageError);
        AppDomain.CurrentDomain.AssemblyResolve+=(o,ev)=>{
            string file=new AssemblyName(ev.Name).Name+".dll";
            return plan.libs.ContainsKey(file)?Assembly.LoadFrom(Path.Combine(libs,file)):null;
        };
        Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
        if(isSpirit||plan.quest){
            NativeLibrary.Load(Path.Combine(game,"oo2core_6_win64.dll"));
            NativeLibrary.Load(Path.Combine(libs,"libzstd.dll"));
        }
        var staging=Path.Combine(here,".setup-"+Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(staging);
        try
        {
            phase(T("설치된 게임에서 필요한 자료를 준비하고 있습니다.","Building files from the installed game."));
            int index=0;
            void Next(Entry item)
            {
                string suffix=item.source.Contains("commoneffects") ?
                    T("공통 효과를 준비하고 있습니다. 몇 분 정도 걸릴 수 있습니다.","Preparing shared effects. This can take a few minutes.") :
                    T("게임 자료를 준비하고 있습니다.","Preparing game resources.");
                phase($"[{++index}/{plan.entries.Length}]  {suffix}");
            }
#if SPIRITS
            Build(plan,game,libs,staging,GameError,local,Next);
#else
            Build(plan,game,libs,staging,GameError,Next);
#endif
            foreach(var pair in plan.payload)
            {
                string path=Path.Combine(staging,pair.Key);
                Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                File.Copy(Input(plan,pair.Key),path);
            }
            File.Copy(Path.Combine(here,"readme.txt"),Path.Combine(staging,"readme.txt"));
            File.WriteAllText(Path.Combine(staging,proofName),version.ToString());
            phase(T("완성된 파일을 확인하고 있습니다.","Verifying prepared files."));
            Validate(plan,staging,false);
            Directory.Move(staging,output);
        }
        finally
        {
            // Only remove files we planned to create in the new GUID directory. Never clean user outputs.
            if(Directory.Exists(staging) && (File.GetAttributes(staging)&FileAttributes.ReparsePoint)==0)
            {
                var known=plan.entries.Select(x=>x.name).Concat(plan.payload.Keys)
                    .Concat(plan.entries.Where(x=>x.source=="regulation.bin").Select(x=>x.name+".sha256"))
                    .Concat(new[]{proofName,"Regulation.sha256","readme.txt"});
                var dirs=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                foreach(var rel in known)
                {
                    string path=Path.GetFullPath(Path.Combine(staging,rel));
                    if(!Inside(path,staging))continue;
                    string dir=Path.GetDirectoryName(path);
                    bool linked=false;
                    while(dir!=null && dir!=staging)
                    {
                        if(Directory.Exists(dir) && (File.GetAttributes(dir)&FileAttributes.ReparsePoint)!=0){linked=true;break;}
                        dirs.Add(dir);
                        dir=Path.GetDirectoryName(dir);
                    }
                    if(!linked&&File.Exists(path))File.Delete(path);
                }
                foreach(var dir in dirs.OrderByDescending(s=>s.Length))
                    if(Directory.Exists(dir)&&!Directory.EnumerateFileSystemEntries(dir).Any())Directory.Delete(dir);
                if(!Directory.EnumerateFileSystemEntries(staging).Any())Directory.Delete(staging);
            }
        }
    }
    [STAThread]
    static int Main(string[] args)
    {
        try
        {
            using var stream=Assembly.GetExecutingAssembly().GetManifestResourceStream("Changes.json")!;
            var plan=JsonSerializer.Deserialize<Plan>(stream)!;
            if(args.Length>0)Console.OutputEncoding=Encoding.UTF8;
            var games=GameDiscovery.Find();
            var game=games.Length==1?games[0]:"";
            var local=FindArt();
            if(args.Length==0)
            {
                ApplicationConfiguration.Initialize();
                return Dialog(plan,game,local);
            }
            for(int i=0;i<args.Length;i++)
            {
                if(args[i]=="--auto")continue;
                if(args[i]=="--game"&&i+1<args.Length)game=args[++i];
                else if(isSpirit&&args[i]=="--appearance"&&i+1<args.Length)local=args[++i];
                else return 64;
            }
            Run(plan,game,local,Console.WriteLine);
            Console.WriteLine("Ready\\"+Profile(plan));
            return 0;
        }
        catch(Exception ex)
        {
            if(args.Length==0)MessageBox.Show(Localize(ex),"Setup",MessageBoxButtons.OK,MessageBoxIcon.Warning);
            else Console.Error.WriteLine(Localize(ex));
            return 1;
        }
    }
}


