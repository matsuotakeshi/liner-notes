"""Shared setup for ZMODEM mail attachments and vault upload retries."""

from test_board import Server
from test_members import auth
from test_runtime import Client


class MailCommands:
    def __init__(self, connector):
        self.connector = connector

    def send(self, data):
        self.connector.protocol.wire.send_bytes(data)

    def line(self):
        return self.connector.protocol.line()

    def close(self):
        self.connector.close()


def register_mail_users(binary, data, members):
    server = Server(binary, data, members=members)
    clients = [Client(server.port) for _ in range(3)]
    try:
        for member_client, login in zip(clients, ('alice', 'bob', 'carol')):
            auth(member_client, login, True)
    finally:
        for member_client in clients:
            member_client.close()
        server.close()


def register_uploader(binary, notes, users):
    server = Server(binary, notes, members=users)
    member = Client(server.port)
    auth(member, 'alice', True)
    member.close()
    server.close()
