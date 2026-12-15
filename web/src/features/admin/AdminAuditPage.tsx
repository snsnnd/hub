import React, { useState } from 'react';
import { useQuery } from '@tanstack/react-query';
import { adminApi } from '../../api/endpoints';
import { Button, EmptyState, ErrorAlert, LoadingBlock, StatusBadge, formatTime } from '../../components/ui';

export function AdminAuditPage() {
  const [actor, setActor] = useState('');
  const [action, setAction] = useState('');
  const [outcome, setOutcome] = useState('');
  const [target, setTarget] = useState('');
  const [cursor, setCursor] = useState<string | undefined>(undefined);
  const [applied, setApplied] = useState({ actor: '', action: '', outcome: '', target: '' });

  const { data, isLoading, error } = useQuery({
    queryKey: ['admin-audit', applied, cursor],
    queryFn: () =>
      adminApi.listAudit({
        actor: applied.actor || undefined,
        action: applied.action || undefined,
        outcome: applied.outcome || undefined,
        target: applied.target || undefined,
        cursor,
        limit: 50,
      }),
  });

  const onSearch = (e: React.FormEvent) => {
    e.preventDefault();
    setCursor(undefined);
    setApplied({ actor: actor.trim(), action: action.trim(), outcome, target: target.trim() });
  };

  return (
    <div className="flex-1 flex flex-col min-h-0">
      {/* Header + Single-row Filter Bar */}
      <div className="px-6 py-4 border-b border-[#E8E8E5] flex flex-wrap items-center justify-between gap-4">
        <div className="flex items-baseline gap-3">
          <h1 className="text-lg font-semibold text-[#161615]">审计日志</h1>
          <span className="text-xs font-mono text-[#8A8A84]">append-only · snapshot cursor</span>
        </div>

        <form onSubmit={onSearch} className="flex flex-wrap items-center gap-2">
          <input
            value={actor}
            onChange={(e) => setActor(e.target.value)}
            placeholder="actor_id"
            className="h-7 w-36 px-2.5 border border-[#D4D4CF] rounded-xl text-xs font-mono focus:outline-none focus:border-[#0B63CE]"
          />
          <input
            value={action}
            onChange={(e) => setAction(e.target.value)}
            placeholder="action"
            className="h-7 w-36 px-2.5 border border-[#D4D4CF] rounded-xl text-xs font-mono focus:outline-none focus:border-[#0B63CE]"
          />
          <select
            value={outcome}
            onChange={(e) => setOutcome(e.target.value)}
            className="h-7 px-2 border border-[#D4D4CF] rounded-xl text-xs bg-white focus:outline-none focus:border-[#0B63CE]"
          >
            <option value="">全部结果</option>
            <option value="success">success</option>
            <option value="denied">denied</option>
            <option value="failure">failure</option>
          </select>
          <input
            value={target}
            onChange={(e) => setTarget(e.target.value)}
            placeholder="target"
            className="h-7 w-36 px-2.5 border border-[#D4D4CF] rounded-xl text-xs font-mono focus:outline-none focus:border-[#0B63CE]"
          />
          <Button type="submit" size="sm">
            筛选
          </Button>
        </form>
      </div>

      <ErrorAlert error={error} />
      {isLoading ? (
        <LoadingBlock />
      ) : !data || data.items.length === 0 ? (
        <div className="p-6">
          <EmptyState title="无匹配的审计事件" />
        </div>
      ) : (
        <div className="flex-1 flex flex-col min-h-0">
          <div className="flex-1 overflow-auto">
            <table className="w-full text-xs border-collapse">
              <thead className="bg-[#F7F7F6] border-b border-[#E8E8E5] text-[#8A8A84] text-[11px] sticky top-0">
                <tr>
                  <th className="text-right py-2.5 pl-6 pr-3 w-16 font-medium">序号</th>
                  <th className="text-left py-2.5 px-3 font-medium">时间</th>
                  <th className="text-left py-2.5 px-3 font-medium">Action</th>
                  <th className="text-left py-2.5 px-3 font-medium">结果</th>
                  <th className="text-left py-2.5 px-3 font-medium">Actor</th>
                  <th className="text-left py-2.5 px-3 font-medium">Target</th>
                  <th className="text-right py-2.5 pl-3 pr-6 font-medium">Request ID</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-[#E8E8E5] font-mono">
                {data.items.map((ev) => (
                  <tr key={ev.id} className="hover:bg-[#F7F7F6]">
                    <td className="py-2.5 pl-6 pr-3 text-right text-[#8A8A84] tabular-nums">{ev.sequence}</td>
                    <td className="py-2.5 px-3 text-[#52524E] whitespace-nowrap tabular-nums">
                      {formatTime(ev.occurred_at)}
                    </td>
                    <td className="py-2.5 px-3 text-[#161615] font-medium">{ev.action}</td>
                    <td className="py-2.5 px-3 whitespace-nowrap">
                      <StatusBadge state={ev.outcome} />
                    </td>
                    <td className="py-2.5 px-3 text-[#52524E] max-w-[220px] truncate">{ev.actor_id || '—'}</td>
                    <td className="py-2.5 px-3 text-[#52524E] max-w-[260px] truncate">{ev.target || '—'}</td>
                    <td className="py-2.5 pl-3 pr-6 text-right text-[#8A8A84]">{ev.request_id.slice(0, 8)}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>

          {(cursor || data.next_cursor) && (
            <div className="px-6 py-3 border-t border-[#E8E8E5] bg-[#F7F7F6]/60 flex justify-end gap-2">
              {cursor && (
                <Button size="sm" variant="secondary" onClick={() => setCursor(undefined)}>
                  回到首页
                </Button>
              )}
              {data.next_cursor && (
                <Button size="sm" variant="secondary" onClick={() => setCursor(data.next_cursor!)}>
                  下一页
                </Button>
              )}
            </div>
          )}
        </div>
      )}
    </div>
  );
}
