package com.gprocontrol.ble;

import android.app.*;
import android.content.*;
import android.content.pm.*;
import android.net.Uri;
import android.provider.Settings;
import android.widget.Toast;
import java.io.*;
import java.net.URL;
import java.security.MessageDigest;
import java.util.Arrays;
import javax.net.ssl.HttpsURLConnection;
import org.json.*;

final class TvUpdate {
    static final String REPO="refkami/MiMonitorTool";
    static final String APK="GProControlBLE.apk";
    private boolean busy;
    private boolean visible(Activity a){return !a.isFinishing() && !a.isDestroyed() && !a.isChangingConfigurations();}

    static String[] latest(String json) throws Exception {
        JSONArray list=new JSONArray(json);
        String[] best=null;
        for(int i=0;i<list.length();i++){
            JSONObject item=list.getJSONObject(i);
            if(item.optBoolean("draft",true) || !item.optBoolean("prerelease"))continue;
            String[] f=item.optString("body").trim().split(" ",-1);
            if(f.length!=5 || !f[0].equals("GPRO1") || !f[1].matches("[0-9]{1,6}([.][0-9]{1,6}){2}-usb[.][1-9][0-9]{0,7}") ||
               !item.optString("tag_name").equals("usb-"+f[1]) || !f[2].matches("[1-9][0-9]{0,8}") ||
               !f[3].matches("[a-f0-9]{64}") || !f[4].matches("[a-f0-9]{64}"))continue;
            if(best==null || Integer.parseInt(f[2])>Integer.parseInt(best[2]))best=f;
        }
        if(best==null)throw new IOException("没有可用的 USB 测试版");
        return best;
    }

    private static byte[] fetch(String url,int limit) throws Exception {
        HttpsURLConnection c=(HttpsURLConnection)new URL(url).openConnection();
        c.setConnectTimeout(12000);
        c.setReadTimeout(20000);
        c.setUseCaches(false);
        c.setRequestProperty("User-Agent","GProControl-TV");
        try {
            int status=c.getResponseCode();
            if(!"https".equals(c.getURL().getProtocol()))throw new IOException("需要 HTTPS");
            if(status!=200)throw new IOException("GitHub HTTP "+status);
            try(InputStream in=c.getInputStream(); ByteArrayOutputStream out=new ByteArrayOutputStream()){
                byte[] block=new byte[16384];
                int n;
                while((n=in.read(block))!=-1){
                    if(out.size()+n>limit)throw new IOException("下载内容过大");
                    out.write(block,0,n);
                }
                return out.toByteArray();
            }
        } finally { c.disconnect(); }
    }
    private static void note(Context c,String msg){Toast.makeText(c,msg,Toast.LENGTH_LONG).show();}
    void check(Activity a){
        if(busy){note(a,"更新操作进行中");return;}
        busy=true;
        note(a,"正在检查测试版更新…");
        new Thread(()->{
            try {
                String[] f=latest(new String(fetch("https://api.github.com/repos/"+REPO+"/releases?per_page=30",2097152),"UTF-8"));
                long current=a.getPackageManager().getPackageInfo(a.getPackageName(),0).getLongVersionCode();
                a.runOnUiThread(()->{
                    busy=false;
                    if(!visible(a))return;
                    if(Long.parseLong(f[2])<=current){note(a,"当前已是最新测试版");return;}
                    new AlertDialog.Builder(a).setTitle("发现电视端 "+f[1])
                        .setMessage("安装时服务会中断。保留已有设置，完成后请重新打开伴侣。")
                        .setNegativeButton("取消",null).setPositiveButton("下载并安装",(d,w)->install(a,f)).show();
                });
            }catch(Exception e){a.runOnUiThread(()->{busy=false;note(a,"检查更新失败，请检查 GitHub 连接或使用电脑端安装");});}
        },"tv-check").start();
    }
    private void install(Activity a,String[] f){
        if(busy)return;
        if(!a.getPackageManager().canRequestPackageInstalls()){
            note(a,"请允许本应用安装更新，然后返回重新检查");
            try { a.startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,Uri.parse("package:"+a.getPackageName()))); }
            catch(RuntimeException e){note(a,"电视系统不支持此操作，请用电脑端安装伴侣");}
            return;
        }
        busy=true;
        note(a,"正在下载并核对安装包…");
        new Thread(()->{
            try {
                byte[] bytes=fetch("https://github.com/"+REPO+"/releases/download/usb-"+f[1]+"/"+APK,16*1024*1024);
                byte[] sha=MessageDigest.getInstance("SHA-256").digest(bytes);
                for(int i=0;i<32;i++)if((sha[i]&255)!=Integer.parseInt(f[4].substring(i*2,i*2+2),16))throw new SecurityException();
                File file=File.createTempFile("preview-",".apk",a.getCacheDir());
                try {
                    try(FileOutputStream out=new FileOutputStream(file)){out.write(bytes);}
                    PackageManager pm=a.getPackageManager();
                    PackageInfo old=pm.getPackageInfo(a.getPackageName(),PackageManager.GET_SIGNING_CERTIFICATES);
                    PackageInfo next=pm.getPackageArchiveInfo(file.getPath(),PackageManager.GET_SIGNING_CERTIFICATES);
                    if(next==null || !old.packageName.equals(next.packageName) || !f[1].equals(next.versionName) ||
                       next.getLongVersionCode()!=Long.parseLong(f[2]) || next.getLongVersionCode()<=old.getLongVersionCode() ||
                       next.signingInfo==null || old.signingInfo==null ||
                       !Arrays.equals(old.signingInfo.getApkContentsSigners(),next.signingInfo.getApkContentsSigners()))throw new SecurityException();
                } finally {file.delete();}
                if(!a.isFinishing()&&!a.isDestroyed())submit(a,bytes);
                else a.runOnUiThread(()->note(a,"更新已取消，当前版本未变"));
            }catch(Exception e){
                a.runOnUiThread(()->note(a,e instanceof SecurityException?"安装包或签名不匹配，已停止更新":"下载或安装失败，请重试或用电脑端更新"));
            }finally{a.runOnUiThread(()->busy=false);}
        },"tv-download").start();
    }
    private static void submit(Activity a,byte[] bytes)throws Exception{
        PackageInstaller installer=a.getPackageManager().getPackageInstaller();
        PackageInstaller.SessionParams params=new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        params.setAppPackageName(a.getPackageName());
        params.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_REQUIRED);
        int id=installer.createSession(params);
        try(PackageInstaller.Session s=installer.openSession(id)){
            try(OutputStream out=s.openWrite("base.apk",0,bytes.length)){out.write(bytes);s.fsync(out);}
            Intent callback=new Intent(a,Result.class);
            PendingIntent pi=PendingIntent.getBroadcast(a,id,callback,PendingIntent.FLAG_UPDATE_CURRENT|PendingIntent.FLAG_MUTABLE);
            s.commit(pi.getIntentSender());
        } catch(Exception ex){installer.abandonSession(id);throw ex;}
    }
    public static final class Result extends BroadcastReceiver {
        @Override public void onReceive(Context c,Intent i){
            int status=i.getIntExtra(PackageInstaller.EXTRA_STATUS,PackageInstaller.STATUS_FAILURE);
            if(status==PackageInstaller.STATUS_PENDING_USER_ACTION){
                Intent confirm=i.getParcelableExtra(Intent.EXTRA_INTENT,Intent.class);
                try{if(confirm!=null){c.startActivity(confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));return;}}
                catch(RuntimeException ignored){}
                note(c,"无法打开系统安装页，请用电脑端安装");
            }else if(status!=PackageInstaller.STATUS_SUCCESS)note(c,"未完成安装，保留原版本");
        }
    }
}
