#ifndef LN_LINK_SCHEMA_H
#define LN_LINK_SCHEMA_H
#define LINK_ARTICLES_SCHEMA                                                                       \
    "CREATE TABLE IF NOT EXISTS link_articles(board INTEGER NOT NULL,origin TEXT NOT NULL,article TEXT NOT NULL,local_id INTEGER UNIQUE NOT NULL,revision INTEGER NOT NULL,kind TEXT NOT NULL,author TEXT NOT NULL,alias TEXT NOT NULL,created INTEGER NOT NULL,parent INTEGER NOT NULL,title TEXT NOT NULL,body_hash TEXT NOT NULL,done INTEGER NOT NULL,actor INTEGER NOT NULL,PRIMARY KEY(board,origin,article))"
#endif
