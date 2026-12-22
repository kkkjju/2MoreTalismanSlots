// SPDX-License-Identifier: GPL-3.0-or-later
using System.Diagnostics;

static partial class Prepare
{
    static int Dialog(Plan plan,string game,string art)
    {
        bool existing=Directory.Exists(output);
        bool wantsArt=isSpirit&&!existing;
        var caption=Title(plan)+"  ·  RC2.1";
        using var window=new Form{
            Text=caption, StartPosition=FormStartPosition.CenterScreen, FormBorderStyle=FormBorderStyle.FixedDialog,
            MinimizeBox=true, MaximizeBox=false, AutoScaleMode=AutoScaleMode.Dpi,
            AutoScaleDimensions=new SizeF(96,96), ClientSize=new Size(638,wantsArt?405:323),
            Font=new Font("Segoe UI",10F), BackColor=Color.White, ForeColor=Color.FromArgb(29,42,52)
        };
        Label TextAt(string text,int top,int height)
        {
            var label=new Label { Text=text,UseMnemonic=false,Left=23,Top=top,Width=592,Height=height };
            window.Controls.Add(label);return label;
        }
        Button ActionAt(string text,int left,int top,int width)
        {
            var btn=new Button{Text=text,Left=left,Top=top,Width=width,Height=34,UseVisualStyleBackColor=true};
            window.Controls.Add(btn);return btn;
        }
        TextBox Field(string label,string value,int top)
        {
            TextAt(label,top,24);
            var box=new TextBox{Text=value,Left=24,Width=478,Top=top+28,AccessibleName=label,PlaceholderText=T("폴더 경로를 입력하거나 선택하세요.","Type a path or browse for the folder.")};
            window.Controls.Add(box);
            var btn=ActionAt(T("찾아보기…","Browse…"),510,top+24,103);
            btn.Click+=(s,e)=>{
                using var dialog=new FolderBrowserDialog{Description=label,UseDescriptionForTitle=true,ShowNewFolderButton=false};
                if(Directory.Exists(box.Text)) dialog.InitialDirectory=box.Text;
                if(dialog.ShowDialog(window)==DialogResult.OK)box.Text=dialog.SelectedPath;
            };
            return box;
        }
        var heading=TextAt(existing?T("준비된 파일 확인","Check existing files"):T("오프라인 모드 설치","Prepare offline mod"),18,35);
        heading.Font=new Font(window.Font.FontFamily,15,FontStyle.Bold);
        TextAt(existing?T("Ready 폴더와 게임 버전을 확인합니다. 기존 파일은 그대로 유지됩니다.",
                "Verify Ready and check the game version. Existing files are left in place."):
            T("게임을 종료해 주세요. 새 Ready 폴더에만 모드를 설치하며 게임과 세이브는 변경하지 않습니다.",
              "Close the game. Setup creates a new Ready folder and leaves the game and saves untouched."),59,50);
        var gameBox=Field(T("엘든 링 게임 폴더","ELDEN RING game folder"),game,111);
        var artBox=wantsArt?Field(T("기존 영체판의 spirits 폴더 또는 마리카 외형 파일 3개가 있는 폴더",
                                    "Existing spirits folder or directory with the three Marika files"),art,193):null;
        int y=wantsArt?278:196;
        var status=TextAt(T("실행 프로필  ","Launch profile  ")+@"Ready\"+Profile(plan),y,40);
        status.ForeColor=Color.FromArgb(32,85,107);
        var bar=new ProgressBar{Left=24,Top=y+42,Width=589,Height=6,Visible=false,Style=ProgressBarStyle.Marquee};
        window.Controls.Add(bar);
        var close=ActionAt(T("닫기","Close"),334,y+67,107);
        close.DialogResult=DialogResult.Cancel;
        var ok=ActionAt(existing?T("검사","Verify"):T("준비","Prepare"),450,y+67,163);
        ok.UseVisualStyleBackColor=false;
        ok.BackColor=Color.FromArgb(22,76,96);ok.ForeColor=Color.White;
        ok.FlatStyle=FlatStyle.Flat;
        window.AcceptButton=ok;
        window.CancelButton=close;
        bool busy=false,done=false;
        int code=2;
        window.FormClosing+=(s,e)=>{ if(busy)e.Cancel=true; };
        ok.Click+=async (s,e)=>{
            if(busy)return;
            if(done){
                try{ Process.Start(new ProcessStartInfo(output){UseShellExecute=true}); window.Close(); }
                catch {MessageBox.Show(window,output,caption);}
                return;
            }
            var chosen=GameDiscovery.Normalize(gameBox.Text);
            if(chosen.Length==0){MessageBox.Show(window,GameError,caption);gameBox.Focus();return;}
            string local=artBox?.Text.Trim().Trim('"')??"";
            if(wantsArt && (string.IsNullOrWhiteSpace(local)||!Path.IsPathFullyQualified(local))){
                MessageBox.Show(window,ArtError,caption);artBox.Focus();return;
            }
            busy=true;
            foreach(Control control in window.Controls)if(control is Button or TextBox)control.Enabled=false;
            bar.Visible=true;
            try
            {
                await Task.Run(()=>Run(plan,chosen,local,text=>window.BeginInvoke((Action)(()=>status.Text=text))));
                done=true;code=0;
                heading.Text=T("사용할 준비가 되었습니다.","Ready to use");
                status.Text=T("Steam에 로그인한 후 ME3로 여세요.  ","Sign in to Steam and open with ME3.  ")+@"Ready\"+Profile(plan);
                ok.Text=T("Ready 폴더 열기","Open Ready");
            }
            catch(Exception ex){
                code=1;
                status.Text=T("준비를 완료하지 못했습니다. 경로와 파일을 확인해 주세요.","Could not finish. Check the paths and files.");
                MessageBox.Show(window,Localize(ex),caption,MessageBoxButtons.OK,MessageBoxIcon.Warning);
            }
            finally
            {
                busy=false;bar.Visible=false;
                if(!done)foreach(Control control in window.Controls)if(control is Button or TextBox)control.Enabled=true;
                ok.Enabled=true;close.Enabled=true;ok.Focus();
            }
        };
        window.ShowDialog();
        return code;
    }
}
