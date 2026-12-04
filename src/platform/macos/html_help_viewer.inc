#include "../../services/chm_archive.hpp"
#import <WebKit/WebKit.h>

namespace {
NSString* chm_string(std::string_view value) {
    auto* utf8=[[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding];
    return utf8 ?: [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSWindowsCP1252StringEncoding];
}

bool chm_local_url(NSURL* url) {
    return [url.scheme isEqualToString:@"x64arm-chm"] && [url.host isEqualToString:@"book"] &&
        !url.user && !url.password && !url.port;
}

NSURL* chm_url(NSString* topic) {
    if(!topic.length)return nil;
    topic=[topic stringByReplacingOccurrencesOfString:@"\\" withString:@"/"];
    if([topic containsString:@":"] || [topic hasPrefix:@"//"])return nil;
    auto* components=[[NSURLComponents alloc] init];
    components.scheme=@"x64arm-chm";
    components.host=@"book";
    const auto fragment=[topic rangeOfString:@"#"];
    if(fragment.location!=NSNotFound){
        const auto raw=[topic substringFromIndex:fragment.location+1];
        components.fragment=raw.stringByRemovingPercentEncoding ?: raw;
        topic=[topic substringToIndex:fragment.location];
    }
    const auto query=[topic rangeOfString:@"?"];
    if(query.location!=NSNotFound)topic=[topic substringToIndex:query.location];
    auto* path=topic.stringByRemovingPercentEncoding ?: topic;
    components.path=[path hasPrefix:@"/"]?path:[@"/" stringByAppendingString:path];
    return components.URL;
}

NSString* chm_mime(NSURL* url) {
    auto* suffix=url.pathExtension.lowercaseString;
    if([suffix isEqualToString:@"htm"] || [suffix isEqualToString:@"html"])return @"text/html";
    if([suffix isEqualToString:@"css"])return @"text/css";
    if([suffix isEqualToString:@"png"])return @"image/png";
    if([suffix isEqualToString:@"gif"])return @"image/gif";
    if([suffix isEqualToString:@"bmp"])return @"image/bmp";
    if([suffix isEqualToString:@"svg"])return @"image/svg+xml";
    if([suffix isEqualToString:@"jpg"] || [suffix isEqualToString:@"jpeg"])return @"image/jpeg";
    if([suffix isEqualToString:@"webp"])return @"image/webp";
    if([suffix isEqualToString:@"ico"])return @"image/x-icon";
    if([suffix isEqualToString:@"woff"])return @"font/woff";
    if([suffix isEqualToString:@"woff2"])return @"font/woff2";
    if([suffix isEqualToString:@"txt"])return @"text/plain";
    return @"application/octet-stream";
}

NSArray<NSArray<NSString*>*>* chm_navigation(const x64arm::chm::Archive& archive,std::string_view filename) {
    const auto raw=archive.read(filename);
    if(!raw)return @[];
    auto* source=chm_string(x64arm::chm::text(*raw));
    auto* objects=[NSRegularExpression regularExpressionWithPattern:@"(?is)<object\\b[^>]*>(.*?)</object\\s*>"
                                                            options:0 error:nullptr];
    auto* parameters=[NSRegularExpression regularExpressionWithPattern:@"(?is)<param\\b([^>]*)>" options:0 error:nullptr];
    auto* attribute=[NSRegularExpression regularExpressionWithPattern:
        @"(?is)\\b(name|value)\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s>]+))" options:0 error:nullptr];
    auto* entries=[NSMutableArray<NSArray<NSString*>*> array];
    for(NSTextCheckingResult* object in [objects matchesInString:source options:0 range:NSMakeRange(0,source.length)]){
        auto* fields=[source substringWithRange:[object rangeAtIndex:1]];
        NSString* title=nil;
        NSString* local=nil;
        for(NSTextCheckingResult* parameter in [parameters matchesInString:fields options:0 range:NSMakeRange(0,fields.length)]){
            auto* field=[fields substringWithRange:[parameter rangeAtIndex:1]];
            NSString* name=nil;
            NSString* value=nil;
            for(NSTextCheckingResult* pair in [attribute matchesInString:field options:0 range:NSMakeRange(0,field.length)]){
                auto* key=[[field substringWithRange:[pair rangeAtIndex:1]] lowercaseString];
                NSString* decoded=nil;
                for(NSUInteger i=2;i<=4;++i)
                    if([pair rangeAtIndex:i].location!=NSNotFound)decoded=[field substringWithRange:[pair rangeAtIndex:i]];
                if([key isEqualToString:@"name"])name=decoded;
                if([key isEqualToString:@"value"])value=decoded;
            }
            if(name && [name caseInsensitiveCompare:@"name"]==NSOrderedSame)title=value;
            if(name && [name caseInsensitiveCompare:@"local"]==NSOrderedSame)local=value;
        }
        if(title.length && chm_url(local)) [entries addObject:@[title,local]];
    }
    return entries;
}
}

@interface X64ArmChmResources : NSObject <WKURLSchemeHandler> {
@public
    std::shared_ptr<const x64arm::chm::Archive> archive;
}
@end

@implementation X64ArmChmResources
- (void)webView:(WKWebView*)view startURLSchemeTask:(id<WKURLSchemeTask>)task {
    (void)view;
    auto* url=task.request.URL;
    try{
        if(chm_local_url(url)){
            const auto entry=archive->read(url.path.UTF8String ?: "");
            if(entry){
                NSData* data=[NSData dataWithBytes:entry->data() length:entry->size()];
                auto* response=[[NSHTTPURLResponse alloc] initWithURL:url statusCode:200 HTTPVersion:@"HTTP/1.1"
                    headerFields:@{@"Content-Type":chm_mime(url),@"Cache-Control":@"no-store",
                    @"Content-Security-Policy":
                    @"default-src x64arm-chm: data:; script-src 'none'; style-src x64arm-chm: 'unsafe-inline'; connect-src 'none'; form-action 'none'; object-src 'none'"}];
                [task didReceiveResponse:response];
                if(data.length)[task didReceiveData:data];
                [task didFinish];
                return;
            }
        }
    }catch(const std::exception&){}
    [task didFailWithError:[NSError errorWithDomain:NSURLErrorDomain code:NSURLErrorResourceUnavailable userInfo:nil]];
}
- (void)webView:(WKWebView*)view stopURLSchemeTask:(id<WKURLSchemeTask>)task {(void)view;(void)task;}
@end

@interface X64ArmHtmlHelpView : NSView <WKNavigationDelegate,NSTableViewDataSource,NSTableViewDelegate> {
    WKWebView* browser_;
    NSArray<NSArray<NSString*>*>* links_;
}
- (instancetype)initWithRequest:(const x64arm::NativeHelpRequest&)request frame:(NSRect)frame url:(NSURL*)url;
@end

@implementation X64ArmHtmlHelpView
- (instancetype)initWithRequest:(const x64arm::NativeHelpRequest&)request frame:(NSRect)frame url:(NSURL*)url {
    self=[super initWithFrame:frame];
    if(!self)return nil;
    auto* configuration=[[WKWebViewConfiguration alloc] init];
    configuration.websiteDataStore=WKWebsiteDataStore.nonPersistentDataStore;
    configuration.defaultWebpagePreferences.allowsContentJavaScript=NO;
    auto* resources=[[X64ArmChmResources alloc] init];
    resources->archive=request.html;
    [configuration setURLSchemeHandler:resources forURLScheme:@"x64arm-chm"];
    browser_=[[WKWebView alloc] initWithFrame:self.bounds configuration:configuration];
    browser_.navigationDelegate=self;
    browser_.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    self.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    if(request.command==1 || request.command==2){
        const auto& index=request.command==1?request.html->contents():request.html->index();
        links_=chm_navigation(*request.html,index);
    }
    if(links_.count){
        auto* split=[[NSSplitView alloc] initWithFrame:self.bounds];
        split.vertical=YES;
        split.dividerStyle=NSSplitViewDividerStyleThin;
        split.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
        auto* column=[[NSTableColumn alloc] initWithIdentifier:@"topics"];
        column.title=request.command==1?@"目錄":@"索引";
        auto* topics=[[NSTableView alloc] initWithFrame:NSZeroRect];
        [topics addTableColumn:column];
        topics.dataSource=self;
        topics.delegate=self;
        auto* scroll=[[NSScrollView alloc] initWithFrame:NSMakeRect(0,0,215,frame.size.height)];
        scroll.hasVerticalScroller=YES;
        scroll.documentView=topics;
        [split addSubview:scroll];
        [split addSubview:browser_];
        [self addSubview:split];
        [split adjustSubviews];
        [split setPosition:215 ofDividerAtIndex:0];
        if(!request.keyword.empty()){
            auto* search=[[NSString alloc] initWithCharacters:reinterpret_cast<const unichar*>(request.keyword.data())
                                                      length:request.keyword.size()];
            const auto row=[links_ indexOfObjectPassingTest:^BOOL(NSArray<NSString*>* entry,NSUInteger i,BOOL* stop){
                (void)i;(void)stop;
                return [entry[0] rangeOfString:search options:NSCaseInsensitiveSearch|NSAnchoredSearch].location!=NSNotFound;
            }];
            if(row!=NSNotFound)[topics scrollRowToVisible:static_cast<NSInteger>(row)];
        }
    }else [self addSubview:browser_];
    [browser_ loadRequest:[NSURLRequest requestWithURL:url]];
    return self;
}
- (NSInteger)numberOfRowsInTableView:(NSTableView*)table {(void)table;return static_cast<NSInteger>(links_.count);}
- (id)tableView:(NSTableView*)table objectValueForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    (void)table;(void)column;return links_[static_cast<NSUInteger>(row)][0];
}
- (void)tableViewSelectionDidChange:(NSNotification*)note {
    NSTableView* table=note.object;
    const auto row=table.selectedRow;
    if(row<0 || static_cast<NSUInteger>(row)>=links_.count)return;
    if(auto* url=chm_url(links_[static_cast<NSUInteger>(row)][1]))
        [browser_ loadRequest:[NSURLRequest requestWithURL:url]];
}
- (void)webView:(WKWebView*)view decidePolicyForNavigationAction:(WKNavigationAction*)action
    decisionHandler:(void (^)(WKNavigationActionPolicy))finish {
    (void)view;finish(chm_local_url(action.request.URL)?WKNavigationActionPolicyAllow:WKNavigationActionPolicyCancel);
}
@end

namespace {
std::uint32_t show_html_help(const x64arm::NativeHelpRequest& request,NSView* anchor) {
    if(!anchor)return 1400;
    auto* url=chm_url(chm_string(request.topic));
    if(!url)return 87;
    auto* render=[[X64ArmHtmlHelpView alloc] initWithRequest:request frame:anchor.bounds url:url];
    if(!render)return 8;
    for(NSView* old in anchor.subviews.copy)
        if([old isKindOfClass:X64ArmHtmlHelpView.class])[old removeFromSuperview];
    [anchor addSubview:render];
    return 0;
}
}
