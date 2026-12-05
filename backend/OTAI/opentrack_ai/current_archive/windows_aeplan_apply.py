"""Commit one reviewed AePlan XML image and its numbered backup through local TxF."""

from contextlib import ExitStack
import ctypes
import os
import uuid

from ..errors import APIError
from . import windows_io
from .tools import sha
from .windows_project_rotation import _hold_dependencies
from .windows_publish import _check_blob, _parent
from .windows_scoped_replace import _file_identity, _ordinary, _read, _security, inspect_current


FILE_SUPPORTS_TRANSACTIONS = 0x00200000
FILE_FLAG_OPEN_REPARSE_POINT = 0x00200000
FILE_FLAG_BACKUP_SEMANTICS = 0x02000000
FILE_ATTRIBUTE_DIRECTORY = 0x10
FILE_READ_ATTRIBUTES = 0x80
FILE_WRITE_ATTRIBUTES = 0x100
READ_CONTROL = 0x00020000
GENERIC_READ_WRITE = 0xc0000000
OPEN_EXISTING = 3
CREATE_NEW = 1
INVALID_HANDLE = ctypes.c_void_p(-1).value


def _need(condition, message):
    if not condition:
        raise APIError('NATIVE_AEPLAN_APPLY_REFUSED', message)


class _TransactionApi:
    def __init__(self, writer, parent):
        self.writer = writer
        flags = ctypes.c_uint32()
        if not writer.api.volume(parent, None, 0, None, None, ctypes.byref(flags), None, 0):
            writer.api.failure('GetVolumeInformationByHandleW(TxF)')
        if not flags.value & FILE_SUPPORTS_TRANSACTIONS:
            raise APIError('NATIVE_AEPLAN_TXF_UNAVAILABLE', 'The selected local NTFS volume does not report TxF support')
        try:
            self.ktm = ctypes.WinDLL('ktmw32', use_last_error=True)
            kernel = writer.api.kernel
            self.begin = self.ktm.CreateTransaction
            self.commit = self.ktm.CommitTransaction
            self.rollback = self.ktm.RollbackTransaction
            self.query = self.ktm.GetTransactionInformation
            self.open_file = kernel.CreateFileTransactedW
            self.delete_file = kernel.DeleteFileTransactedW
            self.truncate = kernel.SetEndOfFile
            self.attributes = kernel.GetFileAttributesW
        except (AttributeError, OSError) as exc:
            raise APIError('NATIVE_AEPLAN_TXF_UNAVAILABLE', 'Windows TxF and KTM entry points must be present') from exc
        handle, number, wide, pointer = ctypes.c_void_p, ctypes.c_uint32, ctypes.c_wchar_p, ctypes.POINTER(ctypes.c_uint32)
        self.begin.argtypes = [handle, handle, number, number, number, number, wide]
        self.begin.restype = handle
        for function in (self.commit, self.rollback, self.truncate):
            function.argtypes, function.restype = [handle], ctypes.c_int
        self.query.argtypes = [handle, pointer, pointer, pointer, pointer, number, wide]
        self.query.restype = ctypes.c_int
        self.open_file.argtypes = [wide, number, number, handle, number, number, handle, handle, handle, handle]
        self.open_file.restype = handle
        self.delete_file.argtypes, self.delete_file.restype = [wide, handle], ctypes.c_int
        self.attributes.argtypes, self.attributes.restype = [wide], number

    @staticmethod
    def _path(path):
        return '\\\\?\\' + str(path)

    def start(self):
        handle = self.begin(None, None, 0, 0, 0, 0, 'OpenTrack reviewed AePlan save')
        if not handle or handle == INVALID_HANDLE:
            self.writer.api.failure('CreateTransaction(AePlan)')
        return handle

    def open(self, transaction, path, *, create=False, directory=False, metadata=False):
        access = FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES if metadata else GENERIC_READ_WRITE | READ_CONTROL
        flags = FILE_FLAG_OPEN_REPARSE_POINT
        if directory:
            flags |= FILE_FLAG_BACKUP_SEMANTICS
        handle = self.open_file(self._path(path), access, windows_io.FILE_SHARE_READ, None,
                                CREATE_NEW if create else OPEN_EXISTING, flags, None, transaction, None, None)
        if not handle or handle == INVALID_HANDLE:
            self.writer.api.failure('CreateFileTransactedW(AePlan)')
        return handle

    def remove_stage(self, transaction, path):
        if not self.delete_file(self._path(path), transaction):
            self.writer.api.failure('DeleteFileTransactedW(AePlan stage)')

    def earlier_slot_is_directory(self, path):
        attrs = self.attributes(self._path(path))
        if attrs == 0xffffffff:
            self.writer.api.failure('GetFileAttributesW(previous AePlan backup slot)')
        return bool(attrs & FILE_ATTRIBUTE_DIRECTORY)

    def outcome(self, transaction):
        value = ctypes.c_uint32()
        if not self.query(transaction, ctypes.byref(value), None, None, None, 0, None):
            return 'unknown'
        return {1: 'undetermined', 2: 'committed', 3: 'rolled_back'}.get(value.value, 'unknown')


def _open_image(api, files, transaction, path, volume, *, create=False):
    handle = api.open(transaction, path, create=create)
    files.callback(api.writer.close, handle)
    snapshot = api.writer.api.snapshot(handle, path, False, volume)
    _ordinary(api.writer, handle, snapshot)
    return handle, snapshot


def _check_image(writer, handle, path, volume, identity, raw, security):
    snapshot = writer.api.snapshot(handle, path, False, volume)
    _ordinary(writer, handle, snapshot)
    _need(_file_identity(snapshot) == identity and _read(writer, handle) == raw and _security(handle) == security,
          'A held AePlan image changed identity, bytes or access control')


def _locked_prior_slots(api, files, transaction, target, volume, ordinal):
    for number in range(1, ordinal):
        prior = target.with_name(f'{target.name}.{number}.backup')
        directory = api.earlier_slot_is_directory(prior)
        handle = api.open(transaction, prior, directory=directory, metadata=True)
        files.callback(api.writer.close, handle)
        api.writer.api.snapshot(handle, prior, directory, volume)


def _rollback(api, transaction, receipt):
    observed = api.outcome(transaction)
    if observed not in ('committed', 'rolled_back'):
        observed = 'rolled_back' if api.rollback(transaction) else api.outcome(transaction)
    receipt['transaction_outcome'] = observed
    if observed == 'committed':
        receipt['commit_completed'] = True
    elif observed == 'rolled_back' or not receipt['commit_attempted']:
        receipt['commit_completed'] = False


def _switch(api, parent, target, mapping, volume, ordinal, before, after, map_bytes, authorize, verify_parent, receipt):
    writer = api.writer
    backup = target.with_name(f'{target.name}.{ordinal}.backup')
    staged = target.with_name(f'.otai-aeplan-{uuid.uuid4().hex}.stage')
    transaction = api.start()
    receipt.update(transaction_outcome='active', backup_path=str(backup))
    try:
        with ExitStack() as files:
            original, initial = _open_image(api, files, transaction, target, volume)
            origin_id, access = _file_identity(initial), _security(original)
            _need(_read(writer, original) == before, 'The transaction-locked AePlan source differs from the reviewed image')
            map_handle, map_snapshot = _open_image(api, files, transaction, mapping, volume)
            map_id, map_access = _file_identity(map_snapshot), _security(map_handle)
            _need(_read(writer, map_handle) == map_bytes, 'The transaction-locked AePlan map differs from the reviewed image')
            _locked_prior_slots(api, files, transaction, target, volume, ordinal)
            _need(not writer.exists(parent, backup.name), 'The reviewed numbered AePlan backup slot is occupied')
            authorize()
            verify_parent()

            backup_handle, backup_snapshot = _open_image(api, files, transaction, backup, volume, create=True)
            backup_id = _file_identity(backup_snapshot)
            _need(_security(backup_handle) == access, 'The numbered backup would inherit different file access controls')
            writer.write_bytes(backup_handle, before)
            _check_image(writer, backup_handle, backup, volume, backup_id, before, access)

            stage_handle, stage_snapshot = _open_image(api, files, transaction, staged, volume, create=True)
            stage_id = _file_identity(stage_snapshot)
            _need(_security(stage_handle) == access, 'The staging file would inherit different file access controls')
            writer.write_bytes(stage_handle, after)
            _check_image(writer, stage_handle, staged, volume, stage_id, after, access)
            _check_image(writer, original, target, volume, origin_id, before, access)
            _check_image(writer, map_handle, mapping, volume, map_id, map_bytes, map_access)
            authorize()
            verify_parent()

            stage_bytes = _read(writer, stage_handle)
            if not writer.seek(original, len(stage_bytes), None, 0) or not api.truncate(original):
                writer.api.failure('SetEndOfFile(transacted AePlan)')
            if not writer.seek(original, 0, None, 0):
                writer.api.failure('SetFilePointerEx(transacted AePlan)')
            writer.write_bytes(original, stage_bytes)
            _check_image(writer, original, target, volume, origin_id, after, access)
            _check_image(writer, backup_handle, backup, volume, backup_id, before, access)
            _check_image(writer, map_handle, mapping, volume, map_id, map_bytes, map_access)
            receipt.update(precommit_stage_verified=True, backup_bytes_verified_in_transaction=True,
                           source_identity=origin_id, backup_identity=backup_id, map_identity=map_id)

        api.remove_stage(transaction, staged)
        authorize()
        verify_parent()
        receipt.update(commit_attempted=True, commit_completed=None)
        if not api.commit(transaction):
            writer.api.failure('CommitTransaction(AePlan)')
        receipt.update(transaction_outcome='committed', commit_completed=True)
        return backup, origin_id, backup_id, map_id, access, map_access
    except Exception:
        if receipt['commit_completed'] is not True:
            _rollback(api, transaction, receipt)
        raise
    finally:
        if not writer.api.close(transaction):
            writer.api.failure('CloseHandle(AePlan transaction)')


def _read_committed(writer, parent, volume, images):
    with ExitStack() as locks:
        handles = []
        for path, _, _, _ in images:
            handle = writer.open(path.name, parent, read_security=True)
            locks.callback(writer.close, handle)
            handles.append(handle)
        for handle, (path, identity, raw, security) in zip(handles, images, strict=True):
            _check_image(writer, handle, path, volume, identity, raw, security)


def _observe(root, path):
    try:
        current = inspect_current(root, path)
        if current is None:
            return {'state': 'absent'}
        identity, checksum = current
        return {'state': 'read', 'identity': identity, 'sha256': checksum}
    except (APIError, OSError):
        return {'state': 'unavailable'}


def apply_aeplan_images(root, target, mapping, backup_ordinal, before, after, map_bytes, dependencies, *, authorize):
    """Update an exact XML image in one transaction with a durable numbered backup."""
    if os.name != 'nt':
        raise APIError('NATIVE_AEPLAN_TXF_UNAVAILABLE', 'AePlan in-place application requires local Windows NTFS with TxF')
    for raw in (before, after, map_bytes):
        _check_blob(raw)
    _need(before and after and map_bytes and before != after, 'Supply distinct nonempty AePlan XML images and the exact map')
    _need(1 <= backup_ordinal <= 2147483647 and mapping == target.with_name(target.name + '.map'),
          'The reviewed backup number or adjacent map identity is invalid')
    backup = target.with_name(f'{target.name}.{backup_ordinal}.backup')
    receipt = {'target_path': str(target), 'backup_path': str(backup), 'map_path': str(mapping),
               'before_sha256': sha(before), 'after_sha256': sha(after), 'map_sha256': sha(map_bytes),
               'transaction_outcome': 'not_started', 'commit_attempted': False, 'commit_completed': False}

    try:
        with ExitStack() as guards:
            _hold_dependencies(guards, root, dependencies)
            writer, parent, _, native, volume, verify = guards.enter_context(_parent(root, target))
            api = _TransactionApi(writer, parent)
            installed, origin_id, backup_id, map_id, access, map_access = _switch(
                api, parent, native, native.with_name(mapping.name), volume, backup_ordinal,
                before, after, map_bytes, authorize, verify, receipt,
            )
            _read_committed(writer, parent, volume, (
                (native, origin_id, after, access), (installed, backup_id, before, access),
                (native.with_name(mapping.name), map_id, map_bytes, map_access),
            ))
            verify()
    except Exception as exc:
        receipt.update(source_observed=_observe(root, target), backup_observed=_observe(root, backup),
                       map_observed=_observe(root, mapping), post_commit_verification=False,
                       cause_code=getattr(exc, 'code', None), reason=str(exc)[:400])
        if receipt['commit_completed'] is True:
            code, message = 'NATIVE_AEPLAN_APPLY_POSTCHECK_FAILED', 'The transaction committed. Inspect the observed source and backup before retrying.'
        elif receipt['commit_completed'] is None:
            code, message = 'NATIVE_AEPLAN_APPLY_OUTCOME_UNKNOWN', 'The commit outcome could not be established. Inspect the observed files.'
        else:
            code = getattr(exc, 'code', None) or 'NATIVE_AEPLAN_APPLY_FAILED'
            message = 'The AePlan transaction did not commit.'
        raise APIError(code, message, receipt) from exc

    return {**receipt, 'transactional_ntfs': True, 'same_file_identity_preserved': True,
            'post_commit_verification': True, 'replacement_applied': True, 'source_modified': True,
            'numbered_backup_verified': True, 'map_unchanged': True}

