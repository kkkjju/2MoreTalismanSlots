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

static partial class Prepare {
 static readonly string here=AppContext.BaseDirectory;
 static readonly string output=Path.Combine(here,"Ready");
 static readonly bool kr=System.Globalization.CultureInfo.CurrentUICulture.TwoLetterISOLanguageName=="ko";
 static string T(string ko,string en)=>kr?ko:en;
 static string Hash(byte[] data)=>Convert.ToHexString(SHA256.HashData(data));
 static void Check(bool ok,string reason){if(!ok)throw new InvalidDataException(reason);}
 static string HashFile(string path){using var str=File.OpenRead(path);return Convert.ToHexString(SHA256.HashData(str));}
 static void ConfirmFile(string path,string expected,string fix) {
  Check(File.Exists(path)&&HashFile(path)==expected,Path.GetFileName(path)+"\n"+fix);
 }
 static string Title(Plan p)=>"2 More Talisman Slots  •  "+(p.quest?"Quest":"Instant");
 static string Input(Plan p,string name)=>Path.Combine(here,"Files",name.EndsWith(".me3")?name+".txt":name);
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
 static void Build(Plan plan,string game,string smith,string root,string gameFix,Action<Entry> next){
  if(plan.quest)typeof(Oodle).GetField("Oodle6Exists",BindingFlags.Static|BindingFlags.NonPublic)!.SetValue(null,true);
  using var fs=ArchiveBinderVirtualFileSystem.FromGameFolder(game,Andre.Core.Game.ER,smith);
  foreach(var ent in plan.entries){
   next(ent);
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
