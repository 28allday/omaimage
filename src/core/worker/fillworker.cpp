// Exemplar patch synthesis on native float pixels. Only original, entirely
// known patches are donors. A deterministic search fills from the boundary;
// no colour values are clipped or quantised. The parent can kill this process
// at any time, because it operates only on a detached copy sent through a pipe.
#include "synthesis.h"

static int run() {
 OmaFillHeader header;
 if(fread(&header,sizeof header,1,stdin)!=1 || header.magic!=OMA_FILL_MAGIC || header.width<8 || header.height<8 ||
    uint64_t(header.width)*header.height>OMA_FILL_MAX_PIXELS || header.width>2048 || header.height>2048 || header.radius<8 || header.radius>512)return 2;
 const int w=header.width,h=header.height,n=w*h;
 std::vector<float> source(n*4),out;
 if(fread(source.data(),sizeof(float)*4,n,stdin)!=size_t(n) || fgetc(stdin)!=EOF)return 2;
 if(const int rc=oma::synthesis::fill(w,h,source,out))return rc;
 if(fwrite(&header,sizeof header,1,stdout)!=1 || fwrite(out.data(),sizeof(float)*4,n,stdout)!=size_t(n) || fflush(stdout))return 5;
 return 0;
}

int main() { try { return run(); } catch (...) { return 6; } }
