"""Record current order costs as paid and archive without formal invoice fields."""
import copy
import json
from .receipt_storage import insert_receipt, read_receipt
from .native_graph import load_graph, save_graph
from .native_bridge import stamp
from .receipts import canonical_request,digest,matches
from .billing_storage import read_document, write_document


def read_payment(db,ident):
    return read_document(db, 'payment', ident)


def mark_order_paid(store,request):
    from .accounting import _Accounting,_request,_money
    from .store import Conflict
    _request(request,('order_uuid',))
    fingerprint=canonical_request('order_paid',request);key=request['request_key'];ident=request['order_uuid']
    with store.connection() as db:
        db.execute('BEGIN IMMEDIATE')
        receipt=read_receipt(db, key)
        if receipt:
            if not matches(receipt['payload'],fingerprint):raise Conflict('Payment request key reused')
            return receipt['result']
        if request['revision']!=store._revision(db):raise Conflict('Costs changed; reopen the cost statement before marking paid')
        view=_Accounting(store,db)
        if ident not in view.orders:raise ValueError('Unknown order')
        selected=view.order(ident)
        if selected['order'].get('archived'):raise Conflict('Restore the order before marking it paid')
        if selected['payment']:raise Conflict('This order is already paid; its payment snapshot is preserved')
        amount=_money(selected['summary']['calculated_invoice_micros'])
        if amount<0:raise ValueError('A paid cost statement must have a nonnegative total')
        if sum(line['invoice_amount_micros'] for line in selected['invoice_lines'])!=amount:
            raise Conflict('Cost statement lines do not match the calculated total')
        payment=dict(schema_version=1,order_uuid=ident,order_title=selected['order']['title'],
            customer_uuid=selected['customer']['id'],customer_name=selected['customer']['name'],
            currency=selected['summary']['currency'],amount_micros=amount,paid_at=stamp(),
            summary=copy.deepcopy(selected['summary']),lines=copy.deepcopy(selected['invoice_lines']))
        row=load_graph(db)
        bundle=row
        order=next(o for o in bundle['tables']['customer_orders'] if o['id']==ident)
        order.update(archived=1,updated_at=payment['paid_at'])
        save_graph(db, bundle)
        write_document(db, 'payment', ident, payment)
        store.event(db,'order_paid',dict(order_uuid=ident,amount_micros=amount,currency=payment['currency'],archived=True))
        result=dict(accepted=True,order_uuid=ident,archived=True,payment=payment,revision=store._revision(db))
        insert_receipt(db, key, digest(fingerprint), result)
        return result
