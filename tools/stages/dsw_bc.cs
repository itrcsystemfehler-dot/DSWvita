// DXT1/DXT5 (BC1/BC3) encoder and LZ4 packer for dsw_packs.py. Windows PowerShell
// compiles it, so nothing has to be installed. Run2(raw, bc): every raw/NAME@WxH.rgba
// -> bc/NAME@WxH.bc, .lz4 and .txt (codec, size, packed size, quality in dB).
using System; using System.IO; using System.Collections.Generic; using System.Threading.Tasks; using System.Globalization;
public static class Bc {
  static int R5(double v){int q=(int)(v*31/255+0.5);return q<0?0:q>31?31:q;} static int G6(double v){int q=(int)(v*63/255+0.5);return q<0?0:q>63?63:q;}
  static int E5(int q){return q<<3|q>>2;} static int E6(int q){return q<<2|q>>4;}
  static double Eval(int[] e,double[] px,double[] w,int[] idx){
    int r0=E5(e[0]),g0=E6(e[1]),b0=E5(e[2]),r1=E5(e[3]),g1=E6(e[4]),b1=E5(e[5]);
    int[] p={r0,g0,b0,r1,g1,b1,(2*r0+r1)/3,(2*g0+g1)/3,(2*b0+b1)/3,(r0+2*r1)/3,(g0+2*g1)/3,(b0+2*b1)/3};
    double tot=0; for(int i=0;i<16;i++){double best=1e30;int bi=0;for(int k=0;k<4;k++){double dr=px[i*3]-p[k*3],dg=px[i*3+1]-p[k*3+1],db=px[i*3+2]-p[k*3+2];double d=dr*dr+dg*dg+db*db;if(d<best){best=d;bi=k;}}idx[i]=bi;tot+=best*w[i];}
    return tot; }
  static readonly double[] W={1,0,2/3.0,1/3.0};
  static void Color(byte[] s,int[] o,byte[] d,int dp,bool zero){
    if(zero){for(int i=0;i<8;i++)d[dp+i]=0;return;}
    double[] px=new double[48],w=new double[16];double sw=0;double[] m=new double[3];
    for(int i=0;i<16;i++){int a=s[o[i]+3];w[i]=a==0?0.02:a/255.0;sw+=w[i];for(int c=0;c<3;c++){px[i*3+c]=s[o[i]+c];m[c]+=w[i]*px[i*3+c];}}
    for(int c=0;c<3;c++)m[c]/=sw;
    double[] cov=new double[9];for(int i=0;i<16;i++)for(int a=0;a<3;a++)for(int b=0;b<3;b++)cov[a*3+b]+=w[i]*(px[i*3+a]-m[a])*(px[i*3+b]-m[b]);
    double[] v={0.9,1.0,0.7};for(int it=0;it<12;it++){double x=cov[0]*v[0]+cov[1]*v[1]+cov[2]*v[2],y=cov[3]*v[0]+cov[4]*v[1]+cov[5]*v[2],z=cov[6]*v[0]+cov[7]*v[1]+cov[8]*v[2];double l=Math.Max(Math.Abs(x),Math.Max(Math.Abs(y),Math.Abs(z)));if(l<1e-9)break;v[0]=x/l;v[1]=y/l;v[2]=z/l;}
    double n=v[0]*v[0]+v[1]*v[1]+v[2]*v[2];double lo=1e30,hi=-1e30;for(int i=0;i<16;i++){double t=((px[i*3]-m[0])*v[0]+(px[i*3+1]-m[1])*v[1]+(px[i*3+2]-m[2])*v[2])/n;if(t<lo)lo=t;if(t>hi)hi=t;}
    int[] best=null;double be=1e30;int[] bidx=new int[16];int[] idx=new int[16];
    foreach(double inset in new double[]{0,1/16.0}){
      double h=hi-(hi-lo)*inset,l=lo+(hi-lo)*inset;
      int[] e={R5(m[0]+v[0]*h),G6(m[1]+v[1]*h),R5(m[2]+v[2]*h),R5(m[0]+v[0]*l),G6(m[1]+v[1]*l),R5(m[2]+v[2]*l)};
      for(int it=0;it<4;it++){double er=Eval(e,px,w,idx);if(er<be){be=er;best=(int[])e.Clone();Array.Copy(idx,bidx,16);}else if(it>0)break;
        double aa=0,ab=0,bb=0;double[] ax=new double[3],bx=new double[3];for(int i=0;i<16;i++){double a=W[idx[i]],b=1-a;aa+=w[i]*a*a;ab+=w[i]*a*b;bb+=w[i]*b*b;for(int c=0;c<3;c++){ax[c]+=w[i]*a*px[i*3+c];bx[c]+=w[i]*b*px[i*3+c];}}
        double det=aa*bb-ab*ab;if(Math.Abs(det)<1e-9)break;double[] f=new double[6];for(int c=0;c<3;c++){f[c]=(ax[c]*bb-bx[c]*ab)/det;f[3+c]=(bx[c]*aa-ax[c]*ab)/det;}
        e=new int[]{R5(f[0]),G6(f[1]),R5(f[2]),R5(f[3]),G6(f[4]),R5(f[5])};}
    }
    bool imp=be>0.5;for(int pass=0;pass<4&&imp;pass++){imp=false;for(int c=0;c<6;c++)foreach(int dl in new int[]{-1,1}){int[] e=(int[])best.Clone();e[c]+=dl;int mx=(c%3==1)?63:31;if(e[c]<0||e[c]>mx)continue;double er=Eval(e,px,w,idx);if(er<be-1e-9){be=er;best=e;Array.Copy(idx,bidx,16);imp=true;}}}
    int c0=best[0]<<11|best[1]<<5|best[2],c1=best[3]<<11|best[4]<<5|best[5];uint bits=0;
    bool swap=c0<c1;if(swap){int t=c0;c0=c1;c1=t;}
    if(c0!=c1)for(int i=0;i<16;i++){int k=bidx[i];if(swap)k^=1;bits|=(uint)k<<(2*i);}
    d[dp]=(byte)c0;d[dp+1]=(byte)(c0>>8);d[dp+2]=(byte)c1;d[dp+3]=(byte)(c1>>8);for(int i=0;i<4;i++)d[dp+4+i]=(byte)(bits>>(8*i));
  }
  static int[] Pal(int a0,int a1){int[] p=new int[8];p[0]=a0;p[1]=a1;if(a0>a1){for(int i=1;i<7;i++)p[i+1]=((7-i)*a0+i*a1)/7;}else{for(int i=1;i<5;i++)p[i+1]=((5-i)*a0+i*a1)/5;p[6]=0;p[7]=255;}return p;}
  static int AErr(int a0,int a1,int[] a,int[] ix){int[] p=Pal(a0,a1);int t=0;for(int i=0;i<16;i++){int b=1<<30,bi=0;for(int k=0;k<8;k++){int d=(a[i]-p[k])*(a[i]-p[k]);if(d<b){b=d;bi=k;}}t+=b;ix[i]=bi;}return t;}
  static void Alpha(byte[] s,int[] o,byte[] d,int dp){
    int[] a=new int[16];int mn=255,mx=0,mn2=255,mx2=0;for(int i=0;i<16;i++){a[i]=s[o[i]+3];mn=Math.Min(mn,a[i]);mx=Math.Max(mx,a[i]);if(a[i]!=0&&a[i]!=255){mn2=Math.Min(mn2,a[i]);mx2=Math.Max(mx2,a[i]);}}
    int[] ix=new int[16],bx=new int[16];int b0=mx,b1=mn;int be;
    if(mn==mx){b0=b1=mn;be=0;}
    else{be=AErr(mx,mn,a,bx);if(mn2<=mx2){int e=AErr(mn2,mx2,a,ix);if(e<be){be=e;b0=mn2;b1=mx2;Array.Copy(ix,bx,16);}}
      bool imp=be>0;for(int pass=0;pass<8&&imp;pass++){imp=false;for(int c=0;c<4;c++){int n0=b0+(c==0?1:c==1?-1:0),n1=b1+(c==2?1:c==3?-1:0);if(n0<0||n0>255||n1<0||n1>255||((n0>n1)!=(b0>b1)))continue;int e=AErr(n0,n1,a,ix);if(e<be){be=e;b0=n0;b1=n1;Array.Copy(ix,bx,16);imp=true;}}}}
    d[dp]=(byte)b0;d[dp+1]=(byte)b1;ulong bits=0;if(b0!=b1||mn!=mx)for(int i=0;i<16;i++)bits|=(ulong)bx[i]<<(3*i);for(int i=0;i<6;i++)d[dp+2+i]=(byte)(bits>>(8*i));
  }
  public static byte[] Encode(byte[] s,int w,int h,bool bc3){
    int bw=(w+3)/4,bh=(h+3)/4,sz=bc3?16:8;byte[] d=new byte[bw*bh*sz];bool[] emp=new bool[bw*bh];
    for(int y=0;y<bh;y++)for(int x=0;x<bw;x++){bool e=true;for(int j=0;j<4&&e;j++)for(int i=0;i<4;i++)if(s[(Math.Min(y*4+j,h-1)*w+Math.Min(x*4+i,w-1))*4+3]!=0){e=false;break;}emp[y*bw+x]=e;}
    Parallel.For(0,bh,y=>{int[] o=new int[16];for(int x=0;x<bw;x++){for(int j=0;j<4;j++)for(int i=0;i<4;i++)o[j*4+i]=(Math.Min(y*4+j,h-1)*w+Math.Min(x*4+i,w-1))*4;
      bool zero=true;for(int j=-1;j<2&&zero;j++)for(int i=-1;i<2;i++){int yy=y+j,xx=x+i;if(yy>=0&&xx>=0&&yy<bh&&xx<bw&&!emp[yy*bw+xx]){zero=false;break;}}
      int p=(y*bw+x)*sz;if(bc3){Alpha(s,o,d,p);p+=8;}Color(s,o,d,p,zero);}});
    return d;}
  public static byte[] Decode(byte[] d,int w,int h,bool bc3){
    int bw=(w+3)/4,sz=bc3?16:8;byte[] s=new byte[w*h*4];
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){int p=((y/4)*bw+x/4)*sz,k=(y%4)*4+x%4,q=(y*w+x)*4;s[q+3]=255;if(bc3){int[] pal=Pal(d[p],d[p+1]);ulong b=0;for(int i=0;i<6;i++)b|=(ulong)d[p+2+i]<<(8*i);s[q+3]=(byte)pal[(int)(b>>(3*k)&7)];p+=8;}
      int c0=d[p]|d[p+1]<<8,c1=d[p+2]|d[p+3]<<8,ix=(d[p+4+k/4]>>(2*(k%4)))&3;int[] a={E5(c0>>11),E6(c0>>5&63),E5(c0&31)},c={E5(c1>>11),E6(c1>>5&63),E5(c1&31)};
      for(int i=0;i<3;i++)s[q+i]=(byte)(ix==0?a[i]:ix==1?c[i]:ix==2?(2*a[i]+c[i])/3:(a[i]+2*c[i])/3);}
    return s;}
  static void Len(List<byte> o,int n){while(n>=255){o.Add(255);n-=255;}o.Add((byte)n);}
  public static byte[] Lz4(byte[] s){
    var o=new List<byte>(s.Length/2+16);int n=s.Length;int[] head=new int[65536],prev=new int[Math.Max(n,1)];for(int i=0;i<65536;i++)head[i]=-1;int anchor=0,p=0;int mf=n-12,le=n-5;
    while(p<mf){int bl=0,bd=0;uint v=BitConverter.ToUInt32(s,p);int hh=(int)(v*2654435761u>>16);int c=head[hh];int tries=64;
      while(c>=0&&p-c<65536&&tries-->0){if(s[c]==s[p]&&s[c+1]==s[p+1]&&s[c+2]==s[p+2]&&s[c+3]==s[p+3]&&(bl==0||(p+bl<le&&s[c+bl]==s[p+bl]))){int l=4;while(p+l<le&&s[c+l]==s[p+l])l++;if(l>bl){bl=l;bd=p-c;if(l>4096)break;}}c=prev[c];}
      prev[p]=head[hh];head[hh]=p;
      if(bl<4){p++;continue;}
      int lit=p-anchor;o.Add((byte)(Math.Min(lit,15)<<4|Math.Min(bl-4,15)));if(lit>=15)Len(o,lit-15);for(int i=0;i<lit;i++)o.Add(s[anchor+i]);o.Add((byte)bd);o.Add((byte)(bd>>8));if(bl-4>=15)Len(o,bl-4-15);
      int e=p+bl;p++;int step=bl>2048?17:1;while(p<e){if(p<mf&&(step==1||p%step==0)){int h2=(int)(BitConverter.ToUInt32(s,p)*2654435761u>>16);prev[p]=head[h2];head[h2]=p;}p++;}anchor=p;}
    int r=n-anchor;o.Add((byte)(Math.Min(r,15)<<4));if(r>=15)Len(o,r-15);for(int i=0;i<r;i++)o.Add(s[anchor+i]);return o.ToArray();}
  public static byte[] UnLz4(byte[] s,int n){byte[] d=new byte[n];int i=0,p=0;while(i<s.Length){int t=s[i++];int l=t>>4;if(l==15){int b;do{b=s[i++];l+=b;}while(b==255);}Array.Copy(s,i,d,p,l);i+=l;p+=l;if(i>=s.Length)break;int off=s[i]|s[i+1]<<8;i+=2;int m=t&15;if(m==15){int b;do{b=s[i++];m+=b;}while(b==255);}m+=4;for(int k=0;k<m;k++,p++)d[p]=d[p-off];}if(p!=n)throw new Exception("len");return d;}
  public static int Run2(string raw,string bc){
    int cnt=0;Parallel.ForEach(Directory.GetFiles(raw,"*.rgba"),new ParallelOptions{MaxDegreeOfParallelism=6},f=>{string b=Path.GetFileNameWithoutExtension(f);string done=Path.Combine(bc,b+".txt");if(File.Exists(done))return;int u=b.LastIndexOf('@');string[] q=b.Substring(u+1).Split('x');int w=int.Parse(q[0]),h=int.Parse(q[1]);byte[] s=File.ReadAllBytes(f);bool op=true;for(int i=3;i<s.Length;i+=4)if(s[i]!=255){op=false;break;}
      byte[] d=Encode(s,w,h,!op);byte[] z=Lz4(d);byte[] y=UnLz4(z,d.Length);for(int i=0;i<d.Length;i++)if(y[i]!=d[i])throw new Exception("lz4 "+b);
      byte[] r=Decode(d,w,h,!op);double e=0;long n=0;for(int i=0;i<s.Length;i+=4){if(s[i+3]==0)continue;n++;double e0=0,e1=0;for(int k=0;k<3;k++){double p=(s[i+k]*s[i+3]-r[i+k]*r[i+3])/255.0;e0+=p*p;double p2=p-(s[i+3]-r[i+3]);e1+=p2*p2;}e+=Math.Max(e0,e1)/3;}
      double psnr=(n==0||e==0)?99:10*Math.Log10(65025.0*n/e);
      File.WriteAllBytes(Path.Combine(bc,b+".bc"),d);File.WriteAllBytes(Path.Combine(bc,b+".lz4"),z);
      File.WriteAllText(done,(op?1:3)+"\t"+d.Length+"\t"+z.Length+"\t"+psnr.ToString("F2",CultureInfo.InvariantCulture));System.Threading.Interlocked.Increment(ref cnt);});return cnt;}
}
