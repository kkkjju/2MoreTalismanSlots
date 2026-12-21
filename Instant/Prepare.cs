// SPDX-License-Identifier: GPL-3.0-or-later
// Offline preparation for 2 More Talisman Slots. No network, launcher, save access or game writes.
using System.Reflection;
using System.Runtime.InteropServices;
using System.Runtime.CompilerServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using SoulsFormats;
using Andre.IO.VFS;

record Entry(string source,string name,string original,string expected,string normalized,Dictionary<string,byte[]> ops);
record Plan(bool quest,Dictionary<string,string> libs,string oodle,string dictionary,Dictionary<string,string> payload,Entry[] entries);

static class Prepare {
 static readonly string here=AppContext.BaseDirectory;
 static readonly string output=Path.Combine(here,"Ready");
 static readonly bool kr=System.Globalization.CultureInfo.CurrentUICulture.TwoLetterISOLanguageName=="ko";
 static string T(string ko,string en)=>kr?ko:en;
 static string Hash(byte[] data)=>Convert.ToHexString(SHA256.HashData(data));
 static void Check(bool ok,string reason){if(!ok)throw new InvalidDataException(reason);}
 static void ConfirmFile(string path,string expected,string fix) {
  Check(File.Exists(path)&&Hash(File.ReadAllBytes(path))==expected,Path.GetFileName(path)+"\n"+fix);
 }
 static string Title(Plan p)=>"2 More Talisman Slots  •  "+(p.quest?"Quest":"Instant");
 static string Input(Plan p,string name)=>Path.Combine(here,"Files",name.EndsWith(".me3")?name+".txt":name);
 static string Pick(string title,string suggestion){
  using var dlg=new FolderBrowserDialog{Description=title,UseDescriptionForTitle=true,ShowNewFolderButton=false,InitialDirectory=suggestion};
  if(dlg.ShowDialog()!=DialogResult.OK)throw new OperationCanceledException();
  return dlg.SelectedPath;
 }
 [STAThread]
 static int Main(string[] args){
  bool ui=args.Length==0;
  try{
   using var stream=Assembly.GetExecutingAssembly().GetManifestResourceStream("Changes.json")!;
   var plan=JsonSerializer.Deserialize<Plan>(stream)!;
   if(ui) ApplicationConfiguration.Initialize();
   if(Directory.Exists(output)){
    Validate(plan,output,true);
    if(ui)MessageBox.Show(T("준비된 파일을 확인했습니다. Ready 폴더에서 아래 프로필을 ME3로 여세요.\n","Verified existing files. Open this ME3 profile in Ready.\n")+Profile(plan),Title(plan));
    return 0;
   }
   Check(!File.Exists(output),"Ready "+T("이름이 사용 중입니다. 새 폴더에 다시 풀어 주세요.","already exists. Extract to a new folder."));
   if(!ui&&args.Length!=2)return 64;
   if(System.Diagnostics.Process.GetProcessesByName("eldenring").Length!=0)
    throw new InvalidOperationException(T("게임을 정상 종료한 후 다시 실행하세요.","Exit ELDEN RING normally, then try again."));
   if(ui&&MessageBox.Show(T("게임을 종료하고 새 폴더에 압축을 풀었는지 확인하세요.\n\n① eldenring.exe가 있는 Game 폴더\n② Libs와 Assets가 있는 Smithbox 3.0.0 폴더\n\n순서대로 선택하면 이 도구 옆의 Ready 폴더에 파일을 만듭니다. 게임이나 세이브는 변경하지 않습니다.",
    "Close the game and extract this archive into a new folder.\n\n1. Choose the Game folder containing eldenring.exe.\n2. Choose the Smithbox 3.0.0 folder containing Libs and Assets.\n\nFiles will be prepared in Ready beside this tool. No game or save edits."),Title(plan),MessageBoxButtons.OKCancel)!=DialogResult.OK)return 2;
   string game=Path.GetFullPath(ui?Pick(T("① 엘든 링 Game 폴더 선택","1. Select the ELDEN RING Game folder"),@"C:\Program Files (x86)\Steam\steamapps\common\ELDEN RING"):args[0]);
   string smith=Path.GetFullPath(ui?Pick(T("② Smithbox 3.0.0 폴더 선택","2. Select the Smithbox 3.0.0 folder"),Environment.GetFolderPath(Environment.SpecialFolder.UserProfile)):args[1]);
   string gameFix=T("지원하는 원본 Game 폴더를 선택하세요. 버전과 원본 파일을 확인하세요.","Choose the supported, unmodified Game folder. Check your game version and original files.");
   string smithFix=T("공식 Smithbox 3.0.0 전체 압축을 풀고 Libs와 Assets의 상위 폴더를 선택하세요.","Extract the full official Smithbox 3.0.0 package. Choose the parent of Libs and Assets.");
   foreach(string root in new[]{game,smith})Check(!here.StartsWith(Path.TrimEndingDirectorySeparator(root)+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase),T("게임 및 Smithbox 밖의 새 폴더를 사용하세요.","Extract outside the game and Smithbox folders."));
   foreach(string f in new[]{"eldenring.exe","Data0.bhd","Data0.bdt","regulation.bin"})Check(File.Exists(Path.Combine(game,f)),f+"\n"+gameFix);
   foreach(var x in plan.payload)ConfirmFile(Input(plan,x.Key),x.Value,T("같은 버전의 ZIP을 새 폴더에 다시 풀어 주세요.","Re-extract this edition to a new folder."));
   string libs=Path.Combine(smith,"Libs");
   foreach(var x in plan.libs)ConfirmFile(Path.Combine(libs,x.Key),x.Value,smithFix);
   ConfirmFile(Path.Combine(smith,"Assets","UXM Dictionaries","EldenRingDictionary.txt"),plan.dictionary,smithFix);
   ConfirmFile(Path.Combine(game,"oo2core_6_win64.dll"),plan.oodle,gameFix);
   AppDomain.CurrentDomain.AssemblyResolve+=(o,e)=>{
    string f=new AssemblyName(e.Name).Name+".dll";
    return plan.libs.ContainsKey(f)?Assembly.LoadFrom(Path.Combine(libs,f)):null;
   };
   Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
   if(plan.quest){
    NativeLibrary.Load(Path.Combine(game,"oo2core_6_win64.dll"));
    NativeLibrary.Load(Path.Combine(libs,"libzstd.dll"));
   }
   string temp=Path.Combine(here,".building-"+Guid.NewGuid().ToString("N"));
   Directory.CreateDirectory(temp);
   try{
    if(ui) {
     Exception? failed=null;
     using var progress=new Form { Text=Title(plan), ClientSize=new Size(485,108), StartPosition=FormStartPosition.CenterScreen,
      FormBorderStyle=FormBorderStyle.FixedDialog, ControlBox=false, AutoScaleMode=AutoScaleMode.Dpi };
     progress.Controls.Add(new Label { Text=T("원본을 읽고 변경분을 적용합니다. 잠시만 기다려 주세요.","Reading local resources and applying changes. Please wait."), AutoSize=true, Left=18,Top=20 });
     progress.Controls.Add(new ProgressBar{Left=18, Top=56, Width=449,Height=25,Style=ProgressBarStyle.Marquee});
     progress.Shown+=async (o,e)=>{
      try{ await Task.Run(()=>Build(plan,game,smith,temp,gameFix)); }
      catch(Exception error){failed=error;}
      finally{progress.Close();}
     };
     progress.ShowDialog();
     if(failed!=null)throw failed;
    } else Build(plan,game,smith,temp,gameFix);
    foreach(var x in plan.payload){
     var path=Path.Combine(temp,x.Key);
     Directory.CreateDirectory(Path.GetDirectoryName(path)!);
     File.Copy(Input(plan,x.Key),path);
    }
    File.Copy(Path.Combine(here,"readme.txt"),Path.Combine(temp,"readme.txt"));
    Validate(plan,temp,false);
    Directory.Move(temp,output);
   }finally{
    if(Directory.Exists(temp)){
     foreach(string rel in plan.entries.Select(x=>x.name).Concat(plan.payload.Keys).Append("readme.txt")){
      string path=Path.Combine(temp,rel);
      if(File.Exists(path))File.Delete(path);
     }
     foreach(string path in Directory.EnumerateDirectories(temp,"*",SearchOption.AllDirectories).OrderByDescending(s=>s.Length)) Directory.Delete(path);
     Directory.Delete(temp);
    }
   }
   if(ui)MessageBox.Show(T("준비가 끝났습니다. Steam에 로그인한 뒤 Ready 폴더에서 아래 프로필을 ME3로 여세요.\n","Preparation complete. Sign in to Steam, then open this ME3 profile inside Ready.\n")+Profile(plan),Title(plan));
   return 0;
  }catch(OperationCanceledException){return 2;}
  catch(Exception ex){
   var msg=T("준비 중단. 게임을 실행하지 않았습니다.\n","Stopped. The game was not launched.\n")+ex.GetBaseException().Message+"\n\n"+T("readme.txt의 문제 해결 항목을 확인하세요.","See Troubleshooting in readme.txt.");
   if(ui)MessageBox.Show(msg,"2 More Talisman Slots",MessageBoxButtons.OK,MessageBoxIcon.Warning);
   else Console.Error.WriteLine(ex);
   return 1;
  }
 }
 static string Profile(Plan p)=>p.quest?"Talismans+Quest.me3":"Talismans.me3";
 static string Invalid(string name)=>name+"\n"+T("파일이 다르거나 누락됐습니다. 기존 Ready를 보관하고 새 폴더에 다시 준비하세요.","Missing or different file. Keep your existing Ready and prepare a fresh copy in another folder.");
 static void Validate(Plan p,string root,bool existing) {
  foreach(var x in p.payload)ConfirmFile(Path.Combine(root,x.Key),x.Value,Invalid(x.Key));
  foreach(var x in p.entries){
   string file=Path.Combine(root,x.name);
   // Smithbox writes a new regulation container. Its decoded contents are checked in Build.
   if(x.source=="regulation.bin"){
    string proof=Path.Combine(root,"Regulation.sha256");
    if(!existing) File.WriteAllText(proof,Hash(File.ReadAllBytes(file)));
    Check(File.Exists(proof),Invalid("Regulation.sha256"));
    ConfirmFile(file,File.ReadAllText(proof),Invalid(x.name));
   }else ConfirmFile(file,x.expected,Invalid(x.name));
  }
  Check(!File.Exists(Path.Combine(root,"talismans","Install","Slots","Default","QuestProgression.enable")),Invalid("QuestProgression.enable"));
 }
 static byte[] Apply(byte[] source,byte[] delta){
  using var reader=new BinaryReader(new MemoryStream(delta));
  using var result=new MemoryStream();
  while(reader.BaseStream.Position<delta.Length){
   int n=reader.ReadInt32();
   if(n>0)result.Write(source,reader.ReadInt32(),n);
   else result.Write(reader.ReadBytes(-n));
  }
  return result.ToArray();
 }
 [MethodImpl(MethodImplOptions.NoInlining)]
 static void Build(Plan plan,string game,string smith,string root,string gameFix){
  if(plan.quest)typeof(Oodle).GetField("Oodle6Exists",BindingFlags.Static|BindingFlags.NonPublic)!.SetValue(null,true);
  using var fs=ArchiveBinderVirtualFileSystem.FromGameFolder(game,Andre.Core.Game.ER,Path.Combine(smith,"Assets","UXM Dictionaries"));
  foreach(var ent in plan.entries){
   bool reg=ent.source=="regulation.bin";
   byte[] src=reg?File.ReadAllBytes(Path.Combine(game,ent.source)):fs.ReadFileOrThrow(ent.source).ToArray();
   if(ent.name.EndsWith(".gfx")){
    int size=BitConverter.ToInt32(src,4);
    Check(size>0&&size<=src.Length,gameFix);Array.Resize(ref src,size);
   }
   Check(Hash(src)==ent.original,ent.source+"\n"+gameFix);
   byte[] dst;
   if(reg){
    var binder=SFUtil.DecryptERRegulation(src);
    foreach(var (key,patch) in ent.ops){
     var part=binder.Files.Single(f=>Path.GetFileName(f.Name)==key);
     part.Bytes=Apply(part.Bytes.ToArray(),patch);
    }
    dst=SFUtil.EncryptERRegulation(binder,binder.Compression);
    var rebuilt=SFUtil.DecryptERRegulation(dst);
    Check(rebuilt.Files.Count==194&&Hash(rebuilt.Write(DCX.Type.None))==ent.normalized,Invalid(ent.name));
   }else if(ent.name.EndsWith(".dcx")){
    var data=DCX.Decompress(src,out var type);
    var patched=Apply(data,ent.ops["content"]);
    Check(Hash(patched)==ent.normalized,Invalid(ent.name));
    dst=DCX.Compress(patched.AsSpan(),type);
   }else dst=Apply(src,ent.ops["content"]);
   if(!reg)Check(Hash(dst)==ent.expected,Invalid(ent.name));
   var path=Path.Combine(root,ent.name);
   Directory.CreateDirectory(Path.GetDirectoryName(path)!);
   using var outputFile=new FileStream(path,FileMode.CreateNew,FileAccess.Write);
   outputFile.Write(dst);
  }
 }
}
