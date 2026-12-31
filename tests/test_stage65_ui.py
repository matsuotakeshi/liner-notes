from pathlib import Path
import sys
import tempfile
from connection_fixture import station_client
from test_board import Server, post
from test_runtime import Client
from member_fixture import login_member
from test_members import auth, PASSWORD
from test_ui import Menu


def run(binary):
    binary = str(Path(binary).resolve())
    with tempfile.TemporaryDirectory(prefix='ui65-') as tmp:
        p = Path(tmp)
        server = Server(binary, p / 'notes', members=p / 'members', language='en')
        with station_client(server, Client) as client:
            auth(client, 'alice', True)
            for i in range(8):
                post(client, 'auto ' + str(i), 'article body ' + str(i))
        server = Server(binary, p / 'notes', members=p / 'members', language='en', menu=True)
        with station_client(server, Menu) as client:
            login_member(client, 'alice', PASSWORD, prompt='> ')
            assert '[Read and search]' in client.cmd('MENUMODE BEGINNER')
            assert '[Read and search]' in client.cmd('PING')
            client.cmd('MENUMODE STANDARD')
            assert '[Read and search]' not in client.cmd('PING')
            assert '[Read and search]' in client.cmd('?')
            assert '[Read and search]' not in client.cmd('MENUMODE EXPERT')
            client.cmd('SCAN ASC ALL * *')
            client.send(b'F\n')
            text = client.until()
            while 'SCAN END' not in text and 'End of' not in text and 'article body 7' not in text:
                text += client.until()
            assert 'article body 7' in text, text
            client.cmd('QUIT', ending='Goodbye')
    print('stage65 menu quantity and continuous reader passed')


if __name__ == '__main__':
    run(sys.argv[1])
