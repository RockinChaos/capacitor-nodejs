import type { ChannelPayloadData as EventPayloadData } from '../../src/definitions';

export class ChannelMessageCodec {
  static serialize(payload: EventPayloadData): string {
    return JSON.stringify(payload);
  }

  static deserialize(channelMessage: string): EventPayloadData {
    return JSON.parse(channelMessage);
  }
}
