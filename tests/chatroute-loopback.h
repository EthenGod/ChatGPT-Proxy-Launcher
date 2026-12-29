// SPDX-License-Identifier: GPL-3.0-only
// Synthetic TLS over IPv4/IPv6 loopback. No driver, external peers or elevation.
namespace {
using namespace route::relay;
bool timeout(SOCKET s){
    DWORD ms=3500;
    return !setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,reinterpret_cast<char*>(&ms),sizeof(ms)) &&
           !setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<char*>(&ms),sizeof(ms));
}
bool transfer(SOCKET s,char* data,int length,bool write){
    while(length && !ending){
        int n=write?send(s,data,length,0):recv(s,data,length,0);
        if(n<=0)return false;
        length-=n;data+=n;
    }
    return length==0;
}
void ExpectBytes(SOCKET socket, const std::string& expected) {
    std::string bytes(expected.size(), '\0');
    CHECK(transfer(socket, bytes.data(), static_cast<int>(bytes.size()), false));
    CHECK(bytes == expected);
}
void SendBytes(SOCKET socket, std::string bytes) {
    CHECK(transfer(socket, bytes.data(), static_cast<int>(bytes.size()), true));
}
void CheckRelayScratch() {
    Scratch scratch;
    Buffer request,response;
    scratch.prepare(256);
    CHECK(!scratch.heap.bytes && scratch.length()==Buffer::small);
    memset(scratch.data(),'a',Buffer::small);
    CHECK(!scratch.retain(request,Buffer::small+1) && !request.bytes);
    CHECK(scratch.retain(request,Buffer::small));
    // A blocked request and a blocked response must both outlive local reuse.
    memset(scratch.data(),'b',Buffer::small);
    CHECK(scratch.retain(response,256));
    memset(scratch.data(),'c',Buffer::small);
    CHECK(!scratch.heap.bytes && scratch.length()==Buffer::small);
    CHECK(std::string_view(request.bytes.get(),Buffer::small)==std::string(Buffer::small,'a'));
    CHECK(std::string_view(response.bytes.get(),256)==std::string(256,'b'));
    CHECK(!scratch.retain(request,256));
    scratch.sent(request,Buffer::small);
    scratch.prepare(Buffer::small);
    CHECK(scratch.heap.bytes && scratch.length()==capacity);
    CHECK(!scratch.retain(request,capacity+1) && !request.bytes);
    scratch.prepare(capacity);
    CHECK(scratch.length()==Buffer::bulk);
    auto bulk=scratch.data();
    CHECK(scratch.retain(request,Buffer::bulk) && request.bytes.get()==bulk);
    CHECK(!scratch.heap.bytes && scratch.length()==Buffer::small);
    scratch.sent(request,Buffer::bulk);
    CHECK(!request.bytes && scratch.data()==bulk);
    scratch.sent(response,256);
    CHECK(!response.bytes && scratch.data()==bulk);
    // A stack-sized read interrupts the short run. The whole run still
    // fits in the medium buffer. Never release a pending write.
    for(unsigned i=2;i<Scratch::shrinkAfter;++i)scratch.sent(response,256);
    CHECK(scratch.data()==bulk);
    scratch.sent(response,Buffer::small);
    CHECK(scratch.length()==capacity);
    for(unsigned i=1;i<Scratch::shrinkAfter;++i)scratch.sent(response,256);
    CHECK(scratch.length()==capacity);
    scratch.prepare(capacity);
    bulk=scratch.data();
    CHECK(scratch.retain(request,Buffer::bulk));
    scratch.prepare(Buffer::small);
    for(unsigned i=0;i<Scratch::shrinkAfter;++i)scratch.sent(response,256);
    CHECK(!scratch.heap.bytes && request.bytes.get()==bulk);
    scratch.sent(request,Buffer::bulk);
    scratch.discard();
    CHECK(!scratch.heap.bytes && !request.bytes);
    CHECK(scratch.retain(response,256));
    scratch.sent(response,256);
    CHECK(!scratch.heap.bytes && !response.bytes);

    // A large download followed by only short uploads must not make
    // the first small reply reclaim a whole bulk buffer.
    Direction upload,download;
    download.size=Buffer::bulk;
    upload.size=256;
    scratch.prepare(download.size);
    CHECK(scratch.length()==Buffer::bulk);
    for(unsigned i=1;i<Scratch::shrinkAfter;++i)upload.complete(scratch,download);
    CHECK(download.size==Buffer::bulk && scratch.length()==Buffer::bulk);
    upload.complete(scratch,download);
    CHECK(!scratch.heap.bytes);
    scratch.prepare(download.size);
    CHECK(!scratch.heap.bytes);

    // Sustained medium messages drop one level. A full medium read must
    // restart that count. The next short packet after idle stays on stack.
    download.size=capacity;
    upload.size=4096;
    scratch.prepare(Buffer::bulk);
    for(unsigned i=1;i<Scratch::shrinkAfter;++i)upload.complete(scratch,download);
    CHECK(scratch.length()==Buffer::bulk);
    download.complete(scratch,upload);
    for(unsigned i=1;i<Scratch::shrinkAfter;++i)upload.complete(scratch,download);
    CHECK(scratch.length()==Buffer::bulk);
    upload.complete(scratch,download);
    CHECK(scratch.length()==capacity && download.size==0);
    scratch.prepare(download.size);
    CHECK(scratch.length()==capacity);
    // Alternating bursts should not keep reallocating. A real idle period
    // restores the fast first shrink for the next independent download.
    scratch.prepare(capacity);
    for(unsigned i=1;i<Scratch::repeatedShrinkAfter;++i)upload.complete(scratch,download);
    CHECK(scratch.length()==Buffer::bulk);
    upload.complete(scratch,download);
    CHECK(scratch.length()==capacity);
    scratch.discard();
    scratch.prepare(Buffer::bulk);
    for(unsigned i=0;i<Scratch::shrinkAfter;++i)upload.complete(scratch,download);
    CHECK(scratch.length()==capacity);
    scratch.discard();
    upload.clearHint();
    scratch.prepare(upload.size);
    CHECK(scratch.length()==Buffer::small);

    // With backpressure, the same field still describes unsent bytes.
    download.size=Buffer::bulk;
    download.offset=17;
    upload.size=256;
    scratch.prepare(download.size);
    CHECK(scratch.retain(download.queued,download.size));
    scratch.prepare(Buffer::small);
    for(unsigned i=0;i<Scratch::shrinkAfter;++i)upload.complete(scratch,download);
    download.clearHint();
    CHECK(!scratch.heap.bytes && download.queued.bytes);
    CHECK(download.size==Buffer::bulk && download.offset==17);
}
void LoopbackCase(const std::string& host, bool deny, bool v6=false, size_t helloSize=0) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Net local, proxy;
    auto dest = v6 ? endpoint(AF_INET6,&in6addr_loopback,0) : endpoint(AF_INET,&address.sin_addr,0);
    CHECK(listenAt(local, dest));
    Net app(socket(dest.si_family, SOCK_STREAM, IPPROTO_TCP));
    const auto length = static_cast<int>(v6 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in));
    CHECK(timeout(app) && !connect(app, reinterpret_cast<sockaddr*>(&dest), length));
    Endpoint remote{}, source{};
    int size = sizeof(remote);
    Net client(accept(local, reinterpret_cast<sockaddr*>(&remote), &size));
    CHECK(client.s != INVALID_SOCKET);
    size = sizeof(source);
    CHECK(!getsockname(app,reinterpret_cast<sockaddr*>(&source),&size));
    CHECK(samePeer(remote,source) && !samePeer(remote,dest));
    TcpOwners owners;
    CHECK(owners.lookup(source,dest)==GetCurrentProcessId());
    CHECK(!owners.lookup(source,source));
    CHECK(owners.confirm(source,dest,GetCurrentProcessId()));
    CHECK(!owners.confirm(source,dest,GetCurrentProcessId()+1));
    CHECK(listenHere(proxy, address));
    proxyPort = address.sin_port;
    auto extensions=Name(host);
    if(helloSize) {
        const auto overhead=Record(Message(extensions)).size()+4;
        CHECK(helloSize>=overhead);
        extensions+="\x00\x15"s+Field(std::string(helloSize-overhead,'\0'));
    }
    const auto hello = Record(Message(extensions));
    route::Counts counts{};
    automation::Handle cancel(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    CHECK(cancel);
    std::thread worker([&] { forwardTls(client, counts, cancel.value); shutdown(client, SD_BOTH); });
    SendBytes(app, hello);
    WSAPOLLFD fd{proxy, POLLRDNORM, 0};
    if (host == "other.invalid") {
        worker.join();
        CHECK(counts.accepted==1 && counts.rejected==1 && !counts.upstream && !counts.response);
        CHECK(WSAPoll(&fd, 1, 50) == 0);
        return;
    }
    CHECK(WSAPoll(&fd, 1, 3000) == 1);
    Net upstream(accept(proxy, nullptr, nullptr));
    CHECK(timeout(upstream));
    ExpectBytes(upstream, "\5\1\0"s);
    SendBytes(upstream, "\5\0"s);
    ExpectBytes(upstream, "\5\1\0\3"s + Field(host, 1) + "\x01\xbb"s);
    if (deny) {
        SendBytes(upstream, "\5\5\0\1"s);
        worker.join();
        CHECK(counts.accepted==1 && !counts.rejected && !counts.upstream && !counts.response);
        char byte;
        CHECK(recv(upstream, &byte, 1, 0) == 0);
        return;
    }
    SendBytes(upstream, "\5\0\0\1\x7f\0\0\1\0\1"s);
    ExpectBytes(upstream, hello);
    SendBytes(upstream, "response\0"s);
    ExpectBytes(app, "response\0"s);
    SendBytes(app, "request\0"s);
    ExpectBytes(upstream, "request\0"s);
    SendBytes(upstream, "again"s);
    ExpectBytes(app, "again"s);
    shutdown(app, SD_SEND);
    char fin;
    CHECK(recv(upstream,&fin,1,0)==0);
    const std::string tail(65536,'f');
    SendBytes(upstream,tail);
    CHECK(!shutdown(upstream, SD_SEND));
    ExpectBytes(app,tail);
    CHECK(recv(app,&fin,1,0)==0);
    worker.join();
    CHECK(counts.accepted==1 && !counts.rejected && counts.upstream==1 && counts.response==1);
}
int LoopbackTests() {
    CheckRelayScratch();
    WSADATA data{};
    CHECK(!WSAStartup(MAKEWORD(2, 2), &data));
    LoopbackCase("chatgpt.com", false);
    LoopbackCase("ab.chatgpt.com", false);
    LoopbackCase("chatgpt.com", true);
    LoopbackCase("other.invalid", false);
    LoopbackCase("chatgpt.com", false, true);
    LoopbackCase("ab.chatgpt.com", true, true);
    LoopbackCase("other.invalid", false, true);
    LoopbackCase("chatgpt.com",false,false,Buffer::small);
    LoopbackCase("ab.chatgpt.com",false,true,Buffer::small+1);
    LoopbackCase("chatgpt.com",false,true,tlsroute::MaxHello+5);
    WSACleanup();
    puts("PASS ChatRoute loopback: IPv4/IPv6 PID, SOCKS5 domains, duplex relay, counters, refusal and unknown SNI.");
    return 0;
}
}
