// Shelf 6, MIT. Public search only. Never send provider tokens to an index.
typedef struct { const char *q; search_list *list; int status; } shelf_job;
static int shelf_rows(char *text, search_list *dest) {
    if (!text || (!strstr(text,"id=\"index\"") && !strstr(text,"magnet:?xt=urn:btih:"))) return 502;
    const char *p=text;
    while ((p=strstr(p,"magnet:?xt=urn:btih:")) && dest->n<150) {
        p+=20;
        const char *end=strstr(p,"</tr>");
        if (!end) break;
        const char *link=strstr(p,"href=\"/torrent/");
        if (!link || link>=end || end-p<41) continue;
        const char *start=strchr(link,'>');
        if (!start || start>=end) continue;
        ++start;
        const char *stop=strstr(start,"</a>");
        if (!stop || stop>end) continue;
        hit h; hit_reset(&h);
        int i=0;
        for (;i<40 && isxdigit((unsigned char)p[i]);++i) h.hash[i]=(char)tolower((unsigned char)p[i]);
        if(i!=40 || (p[40]!='&' && p[40]!='"')) continue;
        h.hash[40]=0;
        char tmp[HTITLE];
        strip_tags(start,(size_t)(stop-start),tmp,sizeof tmp);
        entity_decode(tmp,strlen(tmp),h.title,sizeof h.title);
        if (!h.title[0]) continue;
        strcpy(h.source,"rutor"); strcpy(h.origin,"RuTor");
        snprintf(h.magnet,sizeof h.magnet,"magnet:?xt=urn:btih:%s",h.hash);
        const char *size=strstr(stop,"align=\"right\">");
        if(size && size<end){
            size+=14;
            const char *lt=strchr(size,'<');
            if(lt && lt<end && lt-size<64){
                char value[96];entity_decode(size,(size_t)(lt-size),value,sizeof value);
                h.size_bytes=parse_human_size(value);
            }
        }
        const char *green=strstr(stop,"class=\"green\"");
        if(green && green<end){
            const char *num=strstr(green,"&nbsp;");
            if(num && num+6<end && isdigit((unsigned char)num[6])) h.seeders=atoi(num+6);
        }
        add_hit(dest,&h);p=end;
    }
    return 200;
}
static void *shelf_fetch(void *ctx){
    shelf_job *j=ctx;
    char url[3300],qenc[3100];
    url_encode(j->q,qenc,sizeof qenc);
    snprintf(url,sizeof url,"%s/search/0/0/000/0/%s",env_or("RUTOR_BASE","https://rutor.info"),qenc);
    sbuf b;sb_init(&b);
    j->status=net_get_within(url,7000,&b);
    if(j->status==200)j->status=shelf_rows(b.data,j->list);
    sb_free(&b);
    sb_init(&b);
    snprintf(url,sizeof url,"%s/service/search?size=60&q=%s",env_or("TORRENTS_CSV_BASE","https://torrents-csv.com"),qenc);
    if(net_get_within(url,4000,&b)==200 && b.data){
        const char *items=json_find(b.data,"torrents");
        if(items && *items=='[')j->status=200;
        for(const char* x=json_array_first(items);x && j->list->n<210;x=json_array_next(x)){
            hit h;hit_reset(&h);
            if(!json_valid_hash_field(x,"infohash",h.hash))continue;
            json_string(json_find(x,"name"),h.title,sizeof h.title);
            if(!h.title[0])continue;
            strcpy(h.source,"csv");strcpy(h.origin,"Torrents CSV");
            h.size_bytes=json_num(json_find(x,"size_bytes"),-1);
            h.seeders=(int)json_num(json_find(x,"seeders"),-1);
            snprintf(h.magnet,sizeof h.magnet,"magnet:?xt=urn:btih:%s",h.hash);
            add_hit(j->list,&h);
        }
    }
    sb_free(&b);return NULL;
}
static int shelf_tag(const char *s,const char *word){
    size_t n=strlen(word);
    for(const char *p=s;*p;p++)
        if((p==s||!isalnum((unsigned char)p[-1]))&&!strncasecmp(p,word,n)&&!isalnum((unsigned char)p[n]))return 1;
    return 0;
}
static void shelf_filter(search_list *l,const char *q,const char *platform){
    int a=shelf_tag(q,"ps4")||!strcmp(platform,"ps4"), b=shelf_tag(q,"ps5")||!strcmp(platform,"ps5");
    int f=shelf_tag(q,"fpkg"), k=shelf_tag(q,"pkg");
    if(!a&&!b&&!f&&!k)return;
    int out=0;
    for(int i=0;i<l->n;i++){
        const char *t=l->hits[i].title;
        int ps4=shelf_tag(t,"ps4")||shelf_tag(t,"ps 4")||strcasestr(t,"CUSA");
        int ps5=shelf_tag(t,"ps5")||shelf_tag(t,"ps 5")||strcasestr(t,"PPSA");
        int fake=shelf_tag(t,"fpkg")||shelf_tag(t,"fake pkg")||shelf_tag(t,"f-pkg");
        if((a||b)&&!(a&&ps4)&&!(b&&ps5))continue;
        if((f||k)&&!(f&&fake)&&!(k&&!fake&&shelf_tag(t,"pkg")))continue;
        if(out!=i)l->hits[out]=l->hits[i];
        ++out;
    }
    l->n=out;
}
